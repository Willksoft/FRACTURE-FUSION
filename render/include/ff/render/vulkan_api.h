#pragma once

#include <vulkan/vulkan_core.h>

#include <functional>
#include <stdexcept>

namespace ff {

/// Vulkan no está disponible o ha fallado. El mensaje es para el usuario.
struct VulkanError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
/// La tarjeta gráfica ha dejado de responder: no se puede seguir usando.
struct VulkanLost : VulkanError {
    using VulkanError::VulkanError;
};

#define FF_VK_FUNCTIONS(X)                                                                                     \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceProperties) X(vkQueueSubmit) X(vkQueueWaitIdle) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory)                \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) X(vkUnmapMemory) X(vkCreateCommandPool)                 \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)          \
    X(vkResetCommandPool) X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreatePipelineLayout)           \
    X(vkDestroyPipelineLayout) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCmdCopyBuffer)            \
    X(vkCmdBindPipeline) X(vkCmdBindVertexBuffers) X(vkCmdDraw) X(vkCmdPushConstants) X(vkCmdSetViewport)      \
    X(vkCmdSetScissor) X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass)                   \
    X(vkCmdCopyImageToBuffer) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements)               \
    X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateRenderPass)                      \
    X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer)                                \
    X(vkCmdCopyBufferToImage) X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)            \
    X(vkDestroyDescriptorSetLayout) X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool)                       \
    X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCmdBindDescriptorSets)            \
    X(vkCreateComputePipelines) X(vkCmdDispatch)

/// Funciones de Vulkan obtenidas en tiempo de ejecución. El programa no se
/// enlaza con la biblioteca de Vulkan, así que arranca aunque no esté instalada.
struct VulkanApi {
#define FF_VK_DECLARE(name) PFN_##name name = nullptr;
    FF_VK_FUNCTIONS(FF_VK_DECLARE)
#undef FF_VK_DECLARE

    /// Lanza VulkanError si falta alguna función.
    static VulkanApi load(const std::function<PFN_vkVoidFunction(const char*)>& resolve);
};

void checkVulkan(VkResult result, const char* what);

}  // namespace ff
