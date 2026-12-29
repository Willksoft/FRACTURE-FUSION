#include "ff/render/scene_renderer.h"

#include "gpu_buffer.h"
#include "texture_array.h"
#include "volume_texture.h"

#include "background_frag.h"
#include "background_vert.h"
#include "line_frag.h"
#include "line_vert.h"
#include "mesh_frag.h"
#include "mesh_vert.h"
#include "point_frag.h"
#include "point_vert.h"
#include "volume_frag.h"
#include "volume_vert.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace ff {
namespace {

/// Mismo contenido que el bloque Scene de shaders/scene.glsl.
struct PushConstants {
    float viewProjection[16];
    float cameraPosition[4];
    float cameraRight[4];
    float cameraUp[4];
};
static_assert(sizeof(PushConstants) <= 128, "Vulkan solo garantiza 128 bytes");

constexpr float kLinePull = 0.0012f;
constexpr float kPointPixels = 7;

template <size_t N>
std::span<const uint32_t> code(const uint32_t (&words)[N]) {
    return {words, N};
}

enum class Blend { None, Alpha, Premultiplied };

std::vector<RenderVertex> gridLines() {
    std::vector<RenderVertex> lines;
    const auto add = [&](float x0, float z0, float x1, float z1, std::array<uint8_t, 4> color) {
        // Tramos cortos, para que el desvanecido por distancia sea continuo.
        constexpr int steps = 10;
        for (int i = 0; i < steps; ++i)
            for (int k : {i, i + 1}) {
                const float t = float(k) / steps;
                RenderVertex v{{x0 + (x1 - x0) * t, 0, z0 + (z1 - z0) * t}, {}, {}};
                std::copy(color.begin(), color.end(), v.color);
                lines.push_back(v);
            }
    };
    constexpr int half = 10;
    for (int i = -half; i <= half; ++i) {
        const auto p = float(i);
        const uint8_t alpha = i % 5 == 0 ? 90 : 38;
        add(p, -half, p, half, i == 0 ? std::array<uint8_t, 4>{84, 138, 247, 190} : std::array<uint8_t, 4>{190, 200, 215, alpha});
        add(-half, p, half, p, i == 0 ? std::array<uint8_t, 4>{235, 87, 87, 190} : std::array<uint8_t, 4>{190, 200, 215, alpha});
    }
    return lines;
}

}  // namespace

struct SceneRenderer::Impl {
    VulkanDevice device;
    ImmediateCommands commands;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline background = VK_NULL_HANDLE, mesh = VK_NULL_HANDLE, lines = VK_NULL_HANDLE, points = VK_NULL_HANDLE, smoke = VK_NULL_HANDLE;
    VkPipelineLayout smokeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout imageLayout = VK_NULL_HANDLE;
    VkDescriptorPool imagePool = VK_NULL_HANDLE;
    VkSampler imageSampler = VK_NULL_HANDLE;
    VkDescriptorSet imageSet = VK_NULL_HANDLE;
    std::unique_ptr<TextureArray> images, panorama;
    std::vector<std::unique_ptr<VolumeTexture>> volumes;
    GpuBuffer gridBuffer, meshBuffer;
    uint32_t gridCount = 0, triangleVertices = 0, lineVertices = 0, pointVertices = 0;
    float pointSize = 1, maxPointSize = 1;

    explicit Impl(const VulkanDevice& d) : device(d), commands(device) {}
    ~Impl() {
        const auto& vk = device.api;
        vk.vkDestroyDescriptorPool(device.device, imagePool, nullptr);
        vk.vkDestroySampler(device.device, imageSampler, nullptr);
        vk.vkDestroyDescriptorSetLayout(device.device, imageLayout, nullptr);
        vk.vkDestroyDescriptorPool(device.device, pool, nullptr);
        vk.vkDestroySampler(device.device, sampler, nullptr);
        vk.vkDestroyPipelineLayout(device.device, smokeLayout, nullptr);
        vk.vkDestroyDescriptorSetLayout(device.device, setLayout, nullptr);
        for (VkPipeline p : {background, mesh, lines, points, smoke}) device.api.vkDestroyPipeline(device.device, p, nullptr);
        device.api.vkDestroyPipelineLayout(device.device, layout, nullptr);
    }

    /// Lo que hace falta para que la malla lea sus imágenes.
    void prepareImages() {
        const auto& vk = device.api;
        const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                                   {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}}};
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = uint32_t(bindings.size());
        set.pBindings = bindings.data();
        checkVulkan(vk.vkCreateDescriptorSetLayout(device.device, &set, nullptr, &imageLayout), "preparar las texturas");
        VkSamplerCreateInfo filter{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        filter.magFilter = filter.minFilter = VK_FILTER_LINEAR;
        filter.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        filter.addressModeU = filter.addressModeV = filter.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        filter.maxLod = VK_LOD_CLAMP_NONE;
        checkVulkan(vk.vkCreateSampler(device.device, &filter, nullptr, &imageSampler), "preparar las texturas");
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = info.poolSizeCount = 1;
        info.pPoolSizes = &size;
        checkVulkan(vk.vkCreateDescriptorPool(device.device, &info, nullptr, &imagePool), "preparar las texturas");
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool = imagePool;
        allocation.descriptorSetCount = 1;
        allocation.pSetLayouts = &imageLayout;
        checkVulkan(vk.vkAllocateDescriptorSets(device.device, &allocation, &imageSet), "preparar las texturas");
    }

    /// La tarjeta no debe estar dibujando.
    void setImages(std::unique_ptr<TextureArray>& array, uint32_t binding, const std::vector<std::shared_ptr<const Texture>>& shown) {
        // En una animación casi siempre son las mismas: no se vuelven a copiar.
        if (array && array->images() == shown) return;
        array.reset();
        array = std::make_unique<TextureArray>(device, commands, shown);
        const VkDescriptorImageInfo image{imageSampler, array->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = imageSet;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        device.api.vkUpdateDescriptorSets(device.device, 1, &write, 0, nullptr);
    }

    void prepareSmoke(const VkPushConstantRange& range) {
        const auto& vk = device.api;
        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        bindings[1] = {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = uint32_t(bindings.size());
        set.pBindings = bindings.data();
        checkVulkan(vk.vkCreateDescriptorSetLayout(device.device, &set, nullptr, &setLayout), "preparar el humo");
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &setLayout;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &range;
        checkVulkan(vk.vkCreatePipelineLayout(device.device, &info, nullptr, &smokeLayout), "preparar el humo");
        VkSamplerCreateInfo filter{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        filter.magFilter = filter.minFilter = VK_FILTER_LINEAR;
        filter.addressModeU = filter.addressModeV = filter.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        checkVulkan(vk.vkCreateSampler(device.device, &filter, nullptr, &sampler), "preparar el humo");
    }

    void setVolumes(const std::vector<std::shared_ptr<const Volume>>& shown) {
        const auto& vk = device.api;
        volumes.clear();
        vk.vkDestroyDescriptorPool(device.device, pool, nullptr);
        pool = VK_NULL_HANDLE;
        if (shown.empty()) return;
        const auto count = uint32_t(shown.size());
        const std::array<VkDescriptorPoolSize, 2> sizes{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count},
                                                         {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count}}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = count;
        info.poolSizeCount = uint32_t(sizes.size());
        info.pPoolSizes = sizes.data();
        checkVulkan(vk.vkCreateDescriptorPool(device.device, &info, nullptr, &pool), "preparar el humo");
        for (const auto& v : shown) {
            auto texture = std::make_unique<VolumeTexture>(device, commands, *v);
            VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocation.descriptorPool = pool;
            allocation.descriptorSetCount = 1;
            allocation.pSetLayouts = &setLayout;
            checkVulkan(vk.vkAllocateDescriptorSets(device.device, &allocation, &texture->set), "preparar el humo");
            const VkDescriptorImageInfo image{sampler, texture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkDescriptorBufferInfo buffer{texture->data.buffer, 0, VK_WHOLE_SIZE};
            std::array<VkWriteDescriptorSet, 2> writes{};
            for (uint32_t i = 0; i < 2; ++i) {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = texture->set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = sizes[i].type;
            }
            writes[0].pImageInfo = &image;
            writes[1].pBufferInfo = &buffer;
            vk.vkUpdateDescriptorSets(device.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
            volumes.push_back(std::move(texture));
        }
    }

    GpuBuffer upload(std::initializer_list<std::span<const RenderVertex>> parts) {
        VkDeviceSize size = 0;
        for (const auto& part : parts) size += part.size_bytes();
        if (size == 0) return {};
        GpuBuffer staging(device, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        checkVulkan(device.api.vkMapMemory(device.device, staging.memory, 0, size, 0, &mapped), "copiar la geometría");
        auto* at = static_cast<std::byte*>(mapped);
        for (const auto& part : parts) {
            if (!part.empty()) std::memcpy(at, part.data(), part.size_bytes());
            at += part.size_bytes();
        }
        device.api.vkUnmapMemory(device.device, staging.memory);

        GpuBuffer result(device, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        commands.run([&](VkCommandBuffer cmd) {
            const VkBufferCopy region{0, 0, size};
            device.api.vkCmdCopyBuffer(cmd, staging.buffer, result.buffer, 1, &region);
            VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            ready.srcQueueFamilyIndex = ready.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ready.buffer = result.buffer;
            ready.size = VK_WHOLE_SIZE;
            device.api.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0,
                                            0, nullptr, 1, &ready, 0, nullptr);
        });
        return result;
    }

    VkPipeline makePipeline(VkRenderPass renderPass, VkSampleCountFlagBits samples, std::span<const uint32_t> vertexCode,
                            std::span<const uint32_t> fragmentCode, VkPrimitiveTopology topology, bool usesVertices,
                            bool writesDepth, Blend blends, VkFormat secondFormat = VK_FORMAT_R16G16B16A16_SNORM,
                            VkPipelineLayout pipelineLayout = VK_NULL_HANDLE, bool textured = false) {
        const auto& vk = device.api;
        std::array<VkShaderModule, 2> modules{};
        const auto cleanUp = [&] {
            for (VkShaderModule m : modules) vk.vkDestroyShaderModule(device.device, m, nullptr);
        };
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        for (size_t i = 0; i < 2; ++i) {
            const auto words = i == 0 ? vertexCode : fragmentCode;
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = words.size_bytes();
            info.pCode = words.data();
            const VkResult result = vk.vkCreateShaderModule(device.device, &info, nullptr, &modules[i]);
            if (result != VK_SUCCESS) cleanUp();
            checkVulkan(result, "cargar un shader");
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[i].module = modules[i];
            stages[i].pName = "main";
        }

        const VkVertexInputBindingDescription binding{0, sizeof(RenderVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array<VkVertexInputAttributeDescription, 4> attributes{{
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(RenderVertex, position)},
            {1, 0, secondFormat, offsetof(RenderVertex, normal)},
            {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(RenderVertex, color)},
            {3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(RenderVertex, uv)},
        }};
        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        if (usesVertices) {
            vertexInput.vertexBindingDescriptionCount = 1;
            vertexInput.pVertexBindingDescriptions = &binding;
            vertexInput.vertexAttributeDescriptionCount = textured ? 4 : 3;
            vertexInput.pVertexAttributeDescriptions = attributes.data();
        }
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = topology;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;  // las superficies abiertas se ven por ambos lados
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = samples;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = usesVertices || pipelineLayout;
        depth.depthWriteEnable = writesDepth;
        depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blend.blendEnable = blends != Blend::None;
        blend.srcColorBlendFactor = blends == Blend::Premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blending.attachmentCount = 1;
        blending.pAttachments = &blend;
        const std::array<VkDynamicState, 2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = uint32_t(dynamicStates.size());
        dynamic.pDynamicStates = dynamicStates.data();

        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = uint32_t(stages.size());
        info.pStages = stages.data();
        info.pVertexInputState = &vertexInput;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pDepthStencilState = &depth;
        info.pColorBlendState = &blending;
        info.pDynamicState = &dynamic;
        info.layout = pipelineLayout ? pipelineLayout : layout;
        info.renderPass = renderPass;
        VkPipeline pipeline = VK_NULL_HANDLE;
        const VkResult result = vk.vkCreateGraphicsPipelines(device.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
        cleanUp();
        checkVulkan(result, "preparar el dibujo");
        return pipeline;
    }
};

SceneRenderer::SceneRenderer(const VulkanDevice& device, VkRenderPass renderPass, VkSampleCountFlagBits samples)
    : impl_(std::make_unique<Impl>(device)) {
    Impl& s = *impl_;
    const VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    s.prepareImages();
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &s.imageLayout;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    checkVulkan(device.api.vkCreatePipelineLayout(device.device, &info, nullptr, &s.layout), "preparar el dibujo");

    s.background = s.makePipeline(renderPass, samples, code(background_vert), code(background_frag),
                                  VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, Blend::None);
    s.mesh = s.makePipeline(renderPass, samples, code(mesh_vert), code(mesh_frag),
                            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true, true, Blend::None, VK_FORMAT_R16G16B16A16_SNORM, VK_NULL_HANDLE, true);
    s.lines = s.makePipeline(renderPass, samples, code(line_vert), code(line_frag),
                             VK_PRIMITIVE_TOPOLOGY_LINE_LIST, true, false, Blend::Alpha);
    s.points = s.makePipeline(renderPass, samples, code(point_vert), code(point_frag),
                              VK_PRIMITIVE_TOPOLOGY_POINT_LIST, true, true, Blend::None, VK_FORMAT_R32_SFLOAT);
    s.prepareSmoke(range);
    s.smoke = s.makePipeline(renderPass, samples, code(volume_vert), code(volume_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                             false, false, Blend::Premultiplied, VK_FORMAT_R16G16B16A16_SNORM, s.smokeLayout);
    if (device.largePoints) {
        VkPhysicalDeviceProperties properties;
        device.api.vkGetPhysicalDeviceProperties(device.physical, &properties);
        s.maxPointSize = properties.limits.pointSizeRange[1];
        s.pointSize = std::min(kPointPixels, properties.limits.pointSizeRange[1]);
    }
    s.setImages(s.images, 0, {});
    s.setImages(s.panorama, 1, {});
    const auto grid = gridLines();
    s.gridBuffer = s.upload({grid});
    s.gridCount = uint32_t(grid.size());
}

SceneRenderer::~SceneRenderer() = default;

void SceneRenderer::setMesh(const RenderMesh& mesh) {
    Impl& s = *impl_;
    // Primero se libera la anterior: así dos mallas grandes no ocupan memoria a la
    // vez. Hay que esperar, porque la tarjeta puede estar dibujándola todavía.
    checkVulkan(s.device.api.vkQueueWaitIdle(s.device.queue), "esperar a la tarjeta gráfica");
    s.triangleVertices = s.lineVertices = s.pointVertices = 0;
    s.meshBuffer = {};
    s.setImages(s.images, 0, mesh.textures);
    s.setImages(s.panorama, 1, mesh.panorama);
    s.meshBuffer = s.upload({mesh.triangles, mesh.lines, mesh.points});
    s.triangleVertices = uint32_t(mesh.triangles.size());
    s.lineVertices = uint32_t(mesh.lines.size());
    s.pointVertices = uint32_t(mesh.points.size());
    s.setVolumes(mesh.volumes);
}

ViewArea viewArea(float width, float height, const ViewOptions& options) {
    if (options.aspect <= 0) return {0, 0, width, height};
    const float w = std::max(1.f, std::floor(std::min(width, height * options.aspect))), h = std::max(1.f, std::floor(w / options.aspect));
    return {std::floor((width - w) / 2), std::floor((height - h) / 2), w, h};
}

void SceneRenderer::record(VkCommandBuffer cmd, VkExtent2D extent, const OrbitCamera& camera, const ViewOptions& options) {
    Impl& s = *impl_;
    const auto& vk = s.device.api;
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    vk.vkCmdSetViewport(cmd, 0, 1, &viewport);
    vk.vkCmdSetScissor(cmd, 0, 1, &scissor);

    const Mat4 view = camera.view();
    const ViewArea area = viewArea(viewport.width, viewport.height, options);
    const Mat4 viewProjection = camera.projection(area.width / area.height) * view;
    const Vec3 eye = camera.position();
    PushConstants push{};
    std::copy(viewProjection.data(), viewProjection.data() + 16, push.viewProjection);  // Eigen también guarda por columnas
    for (int k = 0; k < 3; ++k) {
        push.cameraPosition[k] = eye[k];
        push.cameraRight[k] = view(0, k);
        push.cameraUp[k] = view(1, k);
    }
    push.cameraPosition[3] = std::abs(camera.projection(1)(1, 1)) * area.height / 2;
    push.cameraRight[3] = s.pointSize;
    const auto draw = [&](VkPipeline pipeline, VkBuffer buffer, uint32_t count, uint32_t first, float pull) {
        push.cameraUp[3] = pull;
        vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vk.vkCmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        if (buffer) {
            const VkDeviceSize offset = 0;
            vk.vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
        }
        vk.vkCmdDraw(cmd, count, 1, first, 0);
    };

    vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.layout, 0, 1, &s.imageSet, 0, nullptr);
    draw(s.background, VK_NULL_HANDLE, 3, 0, 0);
    const VkViewport picture{area.x, area.y, area.width, area.height, 0, 1};
    const VkRect2D cut{{int32_t(area.x), int32_t(area.y)}, {uint32_t(area.width), uint32_t(area.height)}};
    vk.vkCmdSetViewport(cmd, 0, 1, &picture);
    vk.vkCmdSetScissor(cmd, 0, 1, &cut);
    if (s.triangleVertices) draw(s.mesh, s.meshBuffer.buffer, s.triangleVertices, 0, 0);
    if (s.pointVertices)
        draw(s.points, s.meshBuffer.buffer, s.pointVertices, s.triangleVertices + s.lineVertices, s.maxPointSize);
    // Lo transparente va al final.
    if (options.grid) draw(s.lines, s.gridBuffer.buffer, s.gridCount, 0, 0);
    if (options.wireframe && s.lineVertices)
        draw(s.lines, s.meshBuffer.buffer, s.lineVertices, s.triangleVertices, kLinePull);
    std::vector<const VolumeTexture*> order;
    for (const auto& v : s.volumes) order.push_back(v.get());
    std::sort(order.begin(), order.end(), [&](const VolumeTexture* a, const VolumeTexture* b) {
        return (a->center - eye).squaredNorm() > (b->center - eye).squaredNorm();
    });
    for (const VolumeTexture* v : order) {
        vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.smoke);
        vk.vkCmdPushConstants(cmd, s.smokeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.smokeLayout, 0, 1, &v->set, 0, nullptr);
        vk.vkCmdDraw(cmd, v->slices * 6, 1, 0, 0);
    }
}

}  // namespace ff
