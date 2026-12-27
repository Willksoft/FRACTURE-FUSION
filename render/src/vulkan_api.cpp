#include "ff/render/vulkan_api.h"

#include <string>

namespace ff {

VulkanApi VulkanApi::load(const std::function<PFN_vkVoidFunction(const char*)>& resolve) {
    VulkanApi api;
#define FF_VK_LOAD(name)                                          \
    api.name = reinterpret_cast<PFN_##name>(resolve(#name));      \
    if (!api.name) throw VulkanError("El controlador gráfico no ofrece " #name);
    FF_VK_FUNCTIONS(FF_VK_LOAD)
#undef FF_VK_LOAD
    return api;
}

void checkVulkan(VkResult result, const char* what) {
    if (result == VK_SUCCESS) return;
    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY)
        throw VulkanError(std::string("No hay memoria de vídeo suficiente para ") + what);
    if (result == VK_ERROR_DEVICE_LOST) throw VulkanError("La tarjeta gráfica ha dejado de responder");
    throw VulkanError(std::string("Vulkan ha fallado al ") + what + " (código " + std::to_string(int(result)) + ")");
}

}  // namespace ff
