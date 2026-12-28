#include "volume_texture.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ff {
namespace {

GpuBuffer hostBuffer(const VulkanDevice& device, const void* bytes, size_t size, VkBufferUsageFlags usage) {
    GpuBuffer buffer(device, size, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    checkVulkan(device.api.vkMapMemory(device.device, buffer.memory, 0, size, 0, &mapped), "copiar el humo");
    std::memcpy(mapped, bytes, size);
    device.api.vkUnmapMemory(device.device, buffer.memory);
    return buffer;
}

}  // namespace

std::vector<uint8_t> volumeTexels(const Volume& v) {
    const int nx = v.size[0], ny = v.size[1], nz = v.size[2];
    // Luz que llega a cada celda desde arriba y un lado, capa a capa de arriba abajo.
    std::vector<float> light(v.density.size(), 1);
    const float step = v.voxel * v.opacity * 1.2f;
    for (int j = ny - 2; j >= 0; --j)
        tbb::parallel_for(0, nz, [&](int k) {
            for (int i = 0; i < nx; ++i) {
                const auto from = [&](int x, int z) {
                    if (x < 0 || z < 0 || x >= nx || z >= nz) return 1.f;
                    return light[v.index(x, j + 1, z)] * std::exp(-v.densityAt(x, j + 1, z) * step);
                };
                light[v.index(i, j, k)] = 0.5f * from(i, k) + 0.3f * from(i - 1, k) + 0.2f * from(i, k + 1);
            }
        });
    std::vector<uint8_t> texels(v.density.size() * 4);
    tbb::parallel_for(0, nz, [&](int k) {
        for (size_t n = v.index(0, 0, k); n < v.index(0, 0, k + 1); ++n) {
            texels[4 * n] = uint8_t(std::lround(std::sqrt(float(v.density[n]) / 65535) * 255));
            texels[4 * n + 1] = v.heat[n];
            texels[4 * n + 2] = uint8_t(std::lround(light[n] * 255));
            texels[4 * n + 3] = 255;
        }
    });
    return texels;
}

VolumeTexture::VolumeTexture(const VulkanDevice& device, ImmediateCommands& commands, const Volume& v) : device_(device) {
    const auto& vk = device.api;
    const VkExtent3D size{uint32_t(v.size[0]), uint32_t(v.size[1]), uint32_t(v.size[2])};
    slices = std::clamp(uint32_t(std::hypot(v.size[0], v.size[1], v.size[2]) * 0.8), 16u, 200u);
    center = v.origin + v.extent() / 2;
    VolumeData shown{};
    for (int k = 0; k < 3; ++k) {
        shown.origin[k] = v.origin[k];
        shown.extent[k] = v.extent()[k];
        shown.color[k] = std::pow(v.color[k], 2.2f);
    }
    shown.origin[3] = v.densityScale * v.opacity;
    shown.extent[3] = float(slices);
    data = hostBuffer(device, &shown, sizeof shown, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const auto texels = volumeTexels(v);
    const GpuBuffer staging = hostBuffer(device, texels.data(), texels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    try {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_3D;
        info.format = VK_FORMAT_R8G8B8A8_UNORM;
        info.extent = size;
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        checkVulkan(vk.vkCreateImage(device.device, &info, nullptr, &image_), "el humo");
        VkMemoryRequirements needs;
        vk.vkGetImageMemoryRequirements(device.device, image_, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex = findMemoryType(device, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        checkVulkan(vk.vkAllocateMemory(device.device, &allocation, nullptr, &memory_), "el humo");
        checkVulkan(vk.vkBindImageMemory(device.device, image_, memory_, 0), "el humo");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image_;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_3D;
        viewInfo.format = info.format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        checkVulkan(vk.vkCreateImageView(device.device, &viewInfo, nullptr, &view), "el humo");
        commands.run([&](VkCommandBuffer cmd) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image_;
            barrier.subresourceRange = viewInfo.subresourceRange;
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = size;
            vk.vkCmdCopyBufferToImage(cmd, staging.buffer, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        });
    } catch (...) {
        reset();
        throw;
    }
}

void VolumeTexture::reset() {
    device_.api.vkDestroyImageView(device_.device, view, nullptr);
    device_.api.vkDestroyImage(device_.device, image_, nullptr);
    device_.api.vkFreeMemory(device_.device, memory_, nullptr);
}

}  // namespace ff
