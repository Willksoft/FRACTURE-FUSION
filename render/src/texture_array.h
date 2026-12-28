#pragma once

#include "gpu_buffer.h"

namespace ff {

/// Las imágenes de los materiales, todas del mismo tamaño, en la memoria de la
/// tarjeta. Con muchas se guardan más pequeñas, para que quepan en cualquier equipo.
class TextureArray {
public:
    /// Sin imágenes, queda una blanca de un píxel.
    TextureArray(const VulkanDevice& device, ImmediateCommands& commands, std::vector<std::shared_ptr<const Texture>> images);
    ~TextureArray() { reset(); }
    TextureArray(const TextureArray&) = delete;
    TextureArray& operator=(const TextureArray&) = delete;

    const std::vector<std::shared_ptr<const Texture>>& images() const { return images_; }
    VkImageView view = VK_NULL_HANDLE;

private:
    void reset();
    const VulkanDevice& device_;
    std::vector<std::shared_ptr<const Texture>> images_;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
};

}  // namespace ff
