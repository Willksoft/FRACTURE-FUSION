#include "vulkan_context.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <cstring>

namespace ff {
namespace {

PFN_vkGetInstanceProcAddr loadVulkanLibrary() {
    // La biblioteca queda cargada hasta que termina el programa.
#ifdef _WIN32
    if (HMODULE library = LoadLibraryW(L"vulkan-1.dll"))
        return reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            reinterpret_cast<void*>(GetProcAddress(library, "vkGetInstanceProcAddr")));
#else
    if (void* library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL))
        return reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#endif
    return nullptr;
}

}  // namespace

VulkanContext::VulkanContext(Use use, bool validate) {
    try {
        createInstance(validate);
        chooseDevice(use);
        createDevice();
    } catch (...) {
        shutDown();
        throw;
    }
}

VulkanContext::~VulkanContext() { shutDown(); }

void VulkanContext::shutDown() {
    if (device_.device)
        if (const auto destroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(getInstanceProc_(instance_, "vkDestroyDevice")))
            destroyDevice(device_.device, nullptr);
    if (messenger_) instanceFunction<PFN_vkDestroyDebugUtilsMessengerEXT>("vkDestroyDebugUtilsMessengerEXT")(instance_, messenger_, nullptr);
    if (instance_) instanceFunction<PFN_vkDestroyInstance>("vkDestroyInstance")(instance_, nullptr);
}

std::vector<std::string> VulkanContext::messages() const {
    const std::lock_guard lock(messagesMutex_);
    return messages_;
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanContext::onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                                const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    auto* self = static_cast<VulkanContext*>(user);
    const std::lock_guard lock(self->messagesMutex_);
    self->messages_.emplace_back(data->pMessage);
    return VK_FALSE;
}

void VulkanContext::createInstance(bool validate) {
    getInstanceProc_ = loadVulkanLibrary();
    if (!getInstanceProc_) throw VulkanError("Vulkan no está instalado en este equipo");

    std::vector<const char*> layers, extensions;
    if (validate) {
        const auto enumerate = instanceFunction<PFN_vkEnumerateInstanceLayerProperties>("vkEnumerateInstanceLayerProperties");
        uint32_t count = 0;
        enumerate(&count, nullptr);
        std::vector<VkLayerProperties> available(count);
        enumerate(&count, available.data());
        for (const auto& layer : available)
            validating_ = validating_ || std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0;
        if (validating_) {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "FRACTURE-FUSION";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledLayerCount = uint32_t(layers.size());
    info.ppEnabledLayerNames = layers.data();
    info.enabledExtensionCount = uint32_t(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    const VkResult result = instanceFunction<PFN_vkCreateInstance>("vkCreateInstance")(&info, nullptr, &instance_);
    if (result != VK_SUCCESS) throw VulkanError("No hay ningún controlador de Vulkan que funcione");

    if (validating_) {
        VkDebugUtilsMessengerCreateInfoEXT listener{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        listener.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        listener.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        listener.pfnUserCallback = onMessage;
        listener.pUserData = this;
        checkVulkan(instanceFunction<PFN_vkCreateDebugUtilsMessengerEXT>("vkCreateDebugUtilsMessengerEXT")(
                        instance_, &listener, nullptr, &messenger_), "activar la validación");
    }
}

void VulkanContext::chooseDevice(Use use) {
    const auto enumerate = instanceFunction<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices");
    const auto propertiesOf = instanceFunction<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties");
    const auto queuesOf = instanceFunction<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
    uint32_t count = 0;
    enumerate(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    enumerate(instance_, &count, devices.data());

    int bestScore = -1;
    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties properties;
        propertiesOf(candidate, &properties);
        const int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                          : properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                          : properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 1
                                                                                            : 0;
        if (score <= bestScore) continue;
        uint32_t families = 0;
        queuesOf(candidate, &families, nullptr);
        std::vector<VkQueueFamilyProperties> queues(families);
        queuesOf(candidate, &families, queues.data());
        int family = -1;
        for (uint32_t i = 0; i < families; ++i) {
            const VkQueueFlags flags = queues[i].queueFlags;
            if (use == Use::Draw ? !(flags & VK_QUEUE_GRAPHICS_BIT) : !(flags & VK_QUEUE_COMPUTE_BIT)) continue;
            if (family < 0) family = int(i);
            // Una cola solo de cálculo deja la de dibujo libre para la pantalla.
            if (use == Use::Draw || flags & VK_QUEUE_GRAPHICS_BIT) continue;
            family = int(i);
            break;
        }
        if (family < 0) continue;
        bestScore = score;
        device_.physical = candidate;
        device_.queueFamily = uint32_t(family);
        properties_ = properties;
    }
    if (bestScore < 0) throw VulkanError("No se ha encontrado ninguna tarjeta gráfica compatible con Vulkan");
}

void VulkanContext::createDevice() {
    VkPhysicalDeviceFeatures available, wanted{};
    instanceFunction<PFN_vkGetPhysicalDeviceFeatures>("vkGetPhysicalDeviceFeatures")(device_.physical, &available);
    wanted.largePoints = available.largePoints;
    device_.largePoints = available.largePoints;

    const float priority = 1;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = device_.queueFamily;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.pEnabledFeatures = &wanted;
    checkVulkan(instanceFunction<PFN_vkCreateDevice>("vkCreateDevice")(device_.physical, &info, nullptr, &device_.device),
                "abrir la tarjeta gráfica");
    device_.api = VulkanApi::load([this](const char* name) { return getInstanceProc_(instance_, name); });
    instanceFunction<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(device_.device, device_.queueFamily, 0, &device_.queue);
}

}  // namespace ff
