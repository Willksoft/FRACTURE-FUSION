#pragma once

#include "ff/render/image.h"
#include "ff/render/scene_renderer.h"

#include <string>

namespace ff {

/// Dibuja en imágenes, sin ventana.
class OffscreenRenderer {
public:
    /// Con `validate`, activa las capas de validación de Vulkan si están
    /// instaladas. Lanza VulkanError si no hay ningún dispositivo utilizable.
    explicit OffscreenRenderer(bool validate = false);
    ~OffscreenRenderer();

    Image render(const RenderMesh& mesh, const OrbitCamera& camera, int width, int height,
                 const ViewOptions& options = {});

    std::string deviceName() const;
    bool validating() const;
    /// Problemas que han encontrado las capas de validación hasta ahora.
    std::vector<std::string> validationMessages() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
