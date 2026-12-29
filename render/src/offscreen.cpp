#include "ff/render/offscreen.h"

#include "gpu_buffer.h"
#include "vulkan_context.h"

#include <array>
#include <cstring>

namespace ff {
namespace {

constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;

struct Attachment {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

}  // namespace

struct OffscreenRenderer::Impl {
    VulkanContext context;
    const VulkanDevice& device = context.device();
    uint32_t maxSize = 0;
    VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    std::unique_ptr<SceneRenderer> scene;
    std::unique_ptr<ImmediateCommands> commands;

    void chooseFormats() {
        const VkPhysicalDeviceLimits& limits = context.properties().limits;
        maxSize = limits.maxImageDimension2D;
        if (limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts & VK_SAMPLE_COUNT_4_BIT) samples = VK_SAMPLE_COUNT_4_BIT;
        VkFormatProperties format;
        context.instanceFunction<PFN_vkGetPhysicalDeviceFormatProperties>("vkGetPhysicalDeviceFormatProperties")(
            device.physical, VK_FORMAT_D32_SFLOAT, &format);
        // Vulkan garantiza que uno de estos dos formatos sirve.
        if (!(format.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) depthFormat = VK_FORMAT_X8_D24_UNORM_PACK32;
    }

    void createRenderPass() {
        const bool resolves = samples != VK_SAMPLE_COUNT_1_BIT;
        std::vector<VkAttachmentDescription> attachments(resolves ? 3 : 2);
        for (auto& a : attachments) {
            a.samples = samples;
            a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            a.format = kColorFormat;
            a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
        attachments[1].format = depthFormat;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        auto& result = attachments[resolves ? 2 : 0];  // lo que después se copia a la imagen
        result.samples = VK_SAMPLE_COUNT_1_BIT;
        result.loadOp = resolves ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
        result.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        result.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}, resolve{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color;
        subpass.pDepthStencilAttachment = &depth;
        subpass.pResolveAttachments = resolves ? &resolve : nullptr;
        VkSubpassDependency finish{};
        finish.srcSubpass = 0;
        finish.dstSubpass = VK_SUBPASS_EXTERNAL;
        finish.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        finish.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        finish.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        finish.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = uint32_t(attachments.size());
        info.pAttachments = attachments.data();
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 1;
        info.pDependencies = &finish;
        checkVulkan(device.api.vkCreateRenderPass(device.device, &info, nullptr, &renderPass), "preparar el dibujo");
    }

    Attachment createAttachment(uint32_t w, uint32_t h, VkFormat format, VkSampleCountFlagBits count, VkImageUsageFlags usage) {
        Attachment a;
        try {
            const auto& vk = device.api;
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            info.imageType = VK_IMAGE_TYPE_2D;
            info.format = format;
            info.extent = {w, h, 1};
            info.mipLevels = info.arrayLayers = 1;
            info.samples = count;
            info.tiling = VK_IMAGE_TILING_OPTIMAL;
            info.usage = usage;
            checkVulkan(vk.vkCreateImage(device.device, &info, nullptr, &a.image), "la imagen");
            VkMemoryRequirements needs;
            vk.vkGetImageMemoryRequirements(device.device, a.image, &needs);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = needs.size;
            allocation.memoryTypeIndex = findMemoryType(device, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            checkVulkan(vk.vkAllocateMemory(device.device, &allocation, nullptr, &a.memory), "la imagen");
            checkVulkan(vk.vkBindImageMemory(device.device, a.image, a.memory, 0), "la imagen");
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = a.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format;
            view.subresourceRange = {VkImageAspectFlags(format == depthFormat ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
            checkVulkan(vk.vkCreateImageView(device.device, &view, nullptr, &a.view), "la imagen");
        } catch (...) {
            destroy(a);
            throw;
        }
        return a;
    }

    void destroy(const Attachment& a) {
        device.api.vkDestroyImageView(device.device, a.view, nullptr);
        device.api.vkDestroyImage(device.device, a.image, nullptr);
        device.api.vkFreeMemory(device.device, a.memory, nullptr);
    }

    explicit Impl(bool validate) : context(VulkanContext::Use::Draw, validate) {
        try {
            chooseFormats();
            createRenderPass();
            commands = std::make_unique<ImmediateCommands>(device);
            scene = std::make_unique<SceneRenderer>(device, renderPass, samples);
        } catch (...) {
            shutDown();
            throw;
        }
    }
    ~Impl() { shutDown(); }

    void shutDown() {
        scene.reset();
        commands.reset();
        if (renderPass) device.api.vkDestroyRenderPass(device.device, renderPass, nullptr);
    }
};

OffscreenRenderer::OffscreenRenderer(bool validate) : impl_(std::make_unique<Impl>(validate)) {}
OffscreenRenderer::~OffscreenRenderer() = default;

std::string OffscreenRenderer::deviceName() const { return impl_->context.properties().deviceName; }
bool OffscreenRenderer::validating() const { return impl_->context.validating(); }
std::vector<std::string> OffscreenRenderer::validationMessages() const {
    return impl_->context.messages();
}

Image OffscreenRenderer::render(const RenderMesh& mesh, const OrbitCamera& camera, int width, int height, const ViewOptions& options) {
    Impl& s = *impl_;
    if (width < 1 || height < 1 || uint32_t(width) > s.maxSize || uint32_t(height) > s.maxSize)
        throw VulkanError("El tamaño de la imagen debe estar entre 1 y " + std::to_string(s.maxSize) + " píxeles");
    const auto w = uint32_t(width), h = uint32_t(height);
    const auto& vk = s.device.api;
    s.scene->setMesh(mesh);

    std::vector<Attachment> attachments;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    Image image{width, height, std::vector<uint8_t>(size_t(w) * h * 4)};
    const auto cleanUp = [&] {
        vk.vkDestroyFramebuffer(s.device.device, framebuffer, nullptr);
        for (const auto& a : attachments) s.destroy(a);
    };
    try {
        const bool resolves = s.samples != VK_SAMPLE_COUNT_1_BIT;
        const VkImageUsageFlags color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, result = color | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        attachments.push_back(s.createAttachment(w, h, kColorFormat, s.samples, resolves ? color : result));
        attachments.push_back(s.createAttachment(w, h, s.depthFormat, s.samples, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
        if (resolves) attachments.push_back(s.createAttachment(w, h, kColorFormat, VK_SAMPLE_COUNT_1_BIT, result));
        std::vector<VkImageView> views;
        for (const auto& a : attachments) views.push_back(a.view);
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = s.renderPass;
        info.attachmentCount = uint32_t(views.size());
        info.pAttachments = views.data();
        info.width = w;
        info.height = h;
        info.layers = 1;
        checkVulkan(vk.vkCreateFramebuffer(s.device.device, &info, nullptr, &framebuffer), "la imagen");

        const GpuBuffer pixels(s.device, image.rgba.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        s.commands->run([&](VkCommandBuffer cmd) {
            std::array<VkClearValue, 2> clear{};
            clear[1].depthStencil = {1, 0};
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass = s.renderPass;
            begin.framebuffer = framebuffer;
            begin.renderArea.extent = {w, h};
            begin.clearValueCount = uint32_t(clear.size());
            begin.pClearValues = clear.data();
            vk.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
            s.scene->record(cmd, {w, h}, camera, options);
            vk.vkCmdEndRenderPass(cmd);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {w, h, 1};
            vk.vkCmdCopyImageToBuffer(cmd, attachments.back().image == attachments[1].image ? attachments[0].image : attachments.back().image,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pixels.buffer, 1, &region);
            VkBufferMemoryBarrier readable{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            readable.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            readable.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            readable.srcQueueFamilyIndex = readable.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            readable.buffer = pixels.buffer;
            readable.size = VK_WHOLE_SIZE;
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &readable, 0, nullptr);
        });
        void* mapped = nullptr;
        checkVulkan(vk.vkMapMemory(s.device.device, pixels.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "leer la imagen");
        std::memcpy(image.rgba.data(), mapped, image.rgba.size());
        vk.vkUnmapMemory(s.device.device, pixels.memory);
    } catch (...) {
        cleanUp();
        throw;
    }
    cleanUp();
    return image;
}

}  // namespace ff
