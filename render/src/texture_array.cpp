#include "texture_array.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <bit>
#include <cmath>

namespace ff {
namespace {

/// Copia una imagen al tamaño pedido y detrás sus reducciones a la mitad, hasta un píxel.
void writeLevels(const Texture& t, int size, uint8_t* out) {
    const int nx = std::clamp(int(std::ceil(float(t.width()) / float(size))), 1, 8), ny = std::clamp(int(std::ceil(float(t.height()) / float(size))), 1, 8);
    tbb::parallel_for(0, size, [&](int y) {
        for (int x = 0; x < size; ++x) {
            Vec3 sum = Vec3::Zero();
            float cover = 0;
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i) {
                    const Vec2 at((float(x) + (float(i) + 0.5f) / float(nx)) / float(size), 1 - (float(y) + (float(j) + 0.5f) / float(ny)) / float(size));
                    sum += t.sample(at);
                    cover += t.hasAlpha() ? t.alpha(at) : 1.f;
                }
            uint8_t* p = out + 4 * (size_t(y) * size_t(size) + size_t(x));
            for (int k = 0; k < 3; ++k) p[k] = uint8_t(std::lround(std::clamp(sum[k] / float(nx * ny), 0.f, 1.f) * 255));
            p[3] = uint8_t(std::lround(std::clamp(cover / float(nx * ny), 0.f, 1.f) * 255));
        }
    });
    for (; size > 1; size /= 2) {
        const uint8_t* from = out;
        out += size_t(size) * size_t(size) * 4;
        const size_t row = size_t(size) * 4;
        for (int y = 0; y < size / 2; ++y)
            for (int x = 0; x < size / 2; ++x) {
                const uint8_t* p = from + size_t(2 * y) * row + size_t(x) * 8;
                uint8_t* q = out + 4 * (size_t(y) * size_t(size / 2) + size_t(x));
                for (int k = 0; k < 4; ++k) q[k] = uint8_t((p[k] + p[k + 4] + p[row + size_t(k)] + p[row + size_t(k) + 4] + 2) / 4);
            }
    }
}

}  // namespace

TextureArray::TextureArray(const VulkanDevice& device, ImmediateCommands& commands, std::vector<std::shared_ptr<const Texture>> images)
    : device_(device), images_(std::move(images)) {
    const auto& vk = device.api;
    const Texture white(Image{1, 1, {255, 255, 255, 255}});
    int largest = 1;
    for (const auto& t : images_) largest = std::max({largest, t->width(), t->height()});
    const int limit = images_.size() <= 8 ? 1024 : images_.size() <= 32 ? 512 : 256;
    const int size = std::min(int(std::bit_ceil(unsigned(largest))), limit);
    const auto levels = uint32_t(std::bit_width(unsigned(size))), layers = uint32_t(std::max<size_t>(images_.size(), 1));
    size_t perLayer = 0;
    for (int s = size; s > 0; s /= 2) perLayer += size_t(s) * size_t(s) * 4;

    GpuBuffer staging(device, perLayer * layers, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    checkVulkan(vk.vkMapMemory(device.device, staging.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "copiar las texturas");
    // Se prepara fuera: leer de la memoria de la tarjeta puede ser muy lento.
    std::vector<uint8_t> texels(perLayer);
    std::vector<VkBufferImageCopy> regions;
    for (uint32_t layer = 0; layer < layers; ++layer) {
        writeLevels(images_.empty() ? white : *images_[layer], size, texels.data());
        std::copy(texels.begin(), texels.end(), static_cast<uint8_t*>(mapped) + perLayer * layer);
        VkDeviceSize offset = perLayer * layer;
        for (uint32_t level = 0; level < levels; ++level) {
            const auto s = uint32_t(size) >> level;
            VkBufferImageCopy region{};
            region.bufferOffset = offset;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1};
            region.imageExtent = {s, s, 1};
            regions.push_back(region);
            offset += VkDeviceSize(s) * s * 4;
        }
    }
    vk.vkUnmapMemory(device.device, staging.memory);

    try {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = VK_FORMAT_R8G8B8A8_UNORM;
        info.extent = {uint32_t(size), uint32_t(size), 1};
        info.mipLevels = levels;
        info.arrayLayers = layers;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        checkVulkan(vk.vkCreateImage(device.device, &info, nullptr, &image_), "las texturas");
        VkMemoryRequirements needs;
        vk.vkGetImageMemoryRequirements(device.device, image_, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex = findMemoryType(device, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        checkVulkan(vk.vkAllocateMemory(device.device, &allocation, nullptr, &memory_), "las texturas");
        checkVulkan(vk.vkBindImageMemory(device.device, image_, memory_, 0), "las texturas");
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image_;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        viewInfo.format = info.format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
        checkVulkan(vk.vkCreateImageView(device.device, &viewInfo, nullptr, &view), "las texturas");
        commands.run([&](VkCommandBuffer cmd) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image_;
            barrier.subresourceRange = viewInfo.subresourceRange;
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            vk.vkCmdCopyBufferToImage(cmd, staging.buffer, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(regions.size()), regions.data());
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

void TextureArray::reset() {
    device_.api.vkDestroyImageView(device_.device, view, nullptr);
    device_.api.vkDestroyImage(device_.device, image_, nullptr);
    device_.api.vkFreeMemory(device_.device, memory_, nullptr);
}

}  // namespace ff
