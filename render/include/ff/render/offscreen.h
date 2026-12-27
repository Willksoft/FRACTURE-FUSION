#pragma once

#include "ff/render/scene_renderer.h"

#include <filesystem>
#include <string>

namespace ff {

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;

    const uint8_t* pixel(int x, int y) const { return &rgba[size_t(4 * (y * width + x))]; }
};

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

/// Lanza std::runtime_error si no se puede escribir.
void savePng(const Image& image, const std::filesystem::path& path);

}  // namespace ff
