#pragma once

#include "ff/render/scene_renderer.h"

#include <mutex>
#include <string>
#include <vector>

namespace ff {

/// Vulkan abierto por el propio programa, sin ventana: biblioteca, instancia y dispositivo.
class VulkanContext {
public:
    enum class Use { Draw, Compute };

    /// Con `validate`, activa las capas de validación si están instaladas. Lanza
    /// VulkanError si no hay ningún dispositivo utilizable.
    VulkanContext(Use use, bool validate);
    ~VulkanContext();
    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;

    template <class Fn>
    Fn instanceFunction(const char* name) const {
        const auto fn = reinterpret_cast<Fn>(getInstanceProc_(instance_, name));
        if (!fn) throw VulkanError(std::string("El controlador gráfico no ofrece ") + name);
        return fn;
    }

    const VulkanDevice& device() const { return device_; }
    const VkPhysicalDeviceProperties& properties() const { return properties_; }
    bool validating() const { return validating_; }
    /// Problemas que han encontrado las capas de validación hasta ahora.
    std::vector<std::string> messages() const;

private:
    static VKAPI_ATTR VkBool32 VKAPI_CALL onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                                    const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);
    void createInstance(bool validate);
    void chooseDevice(Use use);
    void createDevice();
    void shutDown();

    PFN_vkGetInstanceProcAddr getInstanceProc_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    bool validating_ = false;
    mutable std::mutex messagesMutex_;
    std::vector<std::string> messages_;
    VulkanDevice device_;
    VkPhysicalDeviceProperties properties_{};
};

}  // namespace ff
