#pragma once

#include "ff/render/camera.h"
#include "ff/render/render_mesh.h"
#include "ff/render/vulkan_api.h"

#include <memory>

namespace ff {

/// Dispositivo ya creado por quien va a mostrar la imagen.
struct VulkanDevice {
    VulkanApi api;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    bool largePoints = false;  ///< Si está activa la función del mismo nombre.
};

struct ViewOptions {
    bool wireframe = false;
    bool grid = true;
    float aspect = 0;  ///< Ancho entre alto de la imagen, centrada en la ventana. 0: la ventana entera.
};

/// Parte de la ventana que ocupa la imagen, en píxeles.
struct ViewArea {
    float x, y, width, height;
};
ViewArea viewArea(float width, float height, const ViewOptions& options);

/// Dibuja la escena dentro de un paso de renderizado ajeno, sea el de una
/// ventana o el de una imagen.
class SceneRenderer {
public:
    SceneRenderer(const VulkanDevice& device, VkRenderPass renderPass, VkSampleCountFlagBits samples);
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    /// Sube la malla a la GPU y espera a que termine. Debe llamarse fuera del
    /// paso de renderizado.
    void setMesh(const RenderMesh& mesh);

    void record(VkCommandBuffer cmd, VkExtent2D extent, const OrbitCamera& camera, const ViewOptions& options);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
