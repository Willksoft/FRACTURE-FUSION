#include "gpu_buffer.h"

namespace ff {

uint32_t findMemoryType(const VulkanDevice& device, uint32_t allowed, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties memory;
    device.api.vkGetPhysicalDeviceMemoryProperties(device.physical, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((allowed & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    throw VulkanError("La tarjeta gráfica no tiene el tipo de memoria necesario");
}

GpuBuffer::GpuBuffer(const VulkanDevice& device, VkDeviceSize size, VkBufferUsageFlags usage,
                     VkMemoryPropertyFlags memoryFlags)
    : device_(&device) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    try {
        checkVulkan(device.api.vkCreateBuffer(device.device, &info, nullptr, &buffer), "la geometría");
        VkMemoryRequirements needs;
        device.api.vkGetBufferMemoryRequirements(device.device, buffer, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex = findMemoryType(device, needs.memoryTypeBits, memoryFlags);
        checkVulkan(device.api.vkAllocateMemory(device.device, &allocation, nullptr, &memory), "la geometría");
        checkVulkan(device.api.vkBindBufferMemory(device.device, buffer, memory, 0), "la geometría");
    } catch (...) {
        reset();
        throw;
    }
}

void GpuBuffer::reset() {
    if (!device_) return;
    device_->api.vkDestroyBuffer(device_->device, buffer, nullptr);
    device_->api.vkFreeMemory(device_->device, memory, nullptr);
    buffer = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
    device_ = nullptr;
}

ImmediateCommands::ImmediateCommands(const VulkanDevice& device) : device_(device) {
    VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    info.queueFamilyIndex = device.queueFamily;
    checkVulkan(device.api.vkCreateCommandPool(device.device, &info, nullptr, &pool_), "preparar órdenes");
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.commandPool = pool_;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    const VkResult result = device.api.vkAllocateCommandBuffers(device.device, &allocation, &cmd_);
    if (result != VK_SUCCESS) device.api.vkDestroyCommandPool(device.device, pool_, nullptr);
    checkVulkan(result, "preparar órdenes");
}

ImmediateCommands::~ImmediateCommands() { device_.api.vkDestroyCommandPool(device_.device, pool_, nullptr); }

void ImmediateCommands::run(const std::function<void(VkCommandBuffer)>& record) {
    const auto& vk = device_.api;
    checkVulkan(vk.vkResetCommandPool(device_.device, pool_, 0), "preparar órdenes");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVulkan(vk.vkBeginCommandBuffer(cmd_, &begin), "grabar órdenes");
    record(cmd_);
    checkVulkan(vk.vkEndCommandBuffer(cmd_), "grabar órdenes");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd_;
    checkVulkan(vk.vkQueueSubmit(device_.queue, 1, &submit, VK_NULL_HANDLE), "enviar órdenes");
    checkVulkan(vk.vkQueueWaitIdle(device_.queue), "esperar a la tarjeta gráfica");
}

}  // namespace ff
