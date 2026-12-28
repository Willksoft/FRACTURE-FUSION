#pragma once

#include "gpu_buffer.h"

namespace ff {

/// Mismo contenido que VolumeData de shaders/volume.glsl.
struct VolumeData {
    float origin[4], extent[4], color[4];
};

/// Valores de la textura de un volumen: raíz de la densidad, calor, luz y 255.
std::vector<uint8_t> volumeTexels(const Volume& volume);

/// Volumen en la memoria de la tarjeta. Se libera al destruirse.
class VolumeTexture {
public:
    VolumeTexture(const VulkanDevice& device, ImmediateCommands& commands, const Volume& volume);
    ~VolumeTexture() { reset(); }
    VolumeTexture(const VolumeTexture&) = delete;
    VolumeTexture& operator=(const VolumeTexture&) = delete;

    VkImageView view = VK_NULL_HANDLE;
    GpuBuffer data;
    VkDescriptorSet set = VK_NULL_HANDLE;
    Vec3 center = Vec3::Zero();
    uint32_t slices = 0;

private:
    void reset();
    const VulkanDevice& device_;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
};

}  // namespace ff
