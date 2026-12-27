#pragma once

#include "ff/render/scene_renderer.h"

namespace ff {

/// Índice de un tipo de memoria con las propiedades pedidas. Lanza VulkanError si no hay.
uint32_t findMemoryType(const VulkanDevice& device, uint32_t allowed, VkMemoryPropertyFlags wanted);

/// Búfer con su propia memoria. Se libera al destruirse.
class GpuBuffer {
public:
    GpuBuffer() = default;
    GpuBuffer(const VulkanDevice& device, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memory);
    ~GpuBuffer() { reset(); }
    GpuBuffer(GpuBuffer&& other) noexcept { swap(other); }
    GpuBuffer& operator=(GpuBuffer&& other) noexcept {
        GpuBuffer moved(std::move(other));
        swap(moved);
        return *this;
    }

    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
    void reset();

    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;

private:
    void swap(GpuBuffer& other) noexcept {
        std::swap(device_, other.device_);
        std::swap(buffer, other.buffer);
        std::swap(memory, other.memory);
    }
    const VulkanDevice* device_ = nullptr;
};

/// Graba y ejecuta unas órdenes sueltas, y espera a que terminen.
class ImmediateCommands {
public:
    explicit ImmediateCommands(const VulkanDevice& device);
    ~ImmediateCommands();
    ImmediateCommands(const ImmediateCommands&) = delete;
    ImmediateCommands& operator=(const ImmediateCommands&) = delete;

    void run(const std::function<void(VkCommandBuffer)>& record);

private:
    const VulkanDevice& device_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
};

}  // namespace ff
