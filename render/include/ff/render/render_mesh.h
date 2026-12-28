#pragma once

#include "ff/geometry.h"

namespace ff {

struct RenderVertex {
    float position[3];
    /// Normalizada a ±32767; el cuarto valor no se usa. En los puntos, los cuatro
    /// primeros bytes son un float con el diámetro (0: tamaño fijo en pantalla).
    int16_t normal[4];
    uint8_t color[4];
};
static_assert(sizeof(RenderVertex) == 24);

/// Geometría preparada para la GPU.
struct RenderMesh {
    std::vector<RenderVertex> triangles, lines, points;
    std::vector<std::shared_ptr<const Volume>> volumes;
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
