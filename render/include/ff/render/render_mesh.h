#pragma once

#include "ff/geometry.h"
#include "ff/texture.h"

namespace ff {

struct RenderVertex {
    float position[3];
    /// Normalizada a ±32767. El cuarto valor es la imagen: 0 ninguna, 1 la primera. Si está
    /// pintada, se le suma 257 por cada 1/126 de la imagen que tapa la pintura. En los puntos, los cuatro
    /// primeros bytes son un float con el diámetro (0: tamaño fijo en pantalla).
    int16_t normal[4];
    uint8_t color[4];  ///< En los triángulos, el cuarto es el mapa de normales: 0 ninguno.
    float uv[2] = {0, 0};  ///< Lugar de la imagen.
};
static_assert(sizeof(RenderVertex) == 32);

/// Geometría preparada para la GPU.
struct RenderMesh {
    std::vector<RenderVertex> triangles, lines, points;
    std::vector<std::shared_ptr<const Volume>> volumes;
    std::vector<std::shared_ptr<const Texture>> textures;
    /// Vacío, o la fotografía de 360° que rodea la escena y la luz que da.
    std::vector<std::shared_ptr<const Texture>> panorama;
    Bounds bounds;
};

enum class ColorMode {
    Material,  ///< Exterior neutro e interior de los cortes en naranja.
    Pieces,    ///< Un color distinto para cada pieza.
};

struct RenderMeshOptions {
    ColorMode color = ColorMode::Material;
    float smoothAngle = 40;  ///< Grados a partir de los que una arista se ve dura.
};

RenderMesh buildRenderMesh(const Geometry& geometry, const RenderMeshOptions& options = {});

}  // namespace ff
