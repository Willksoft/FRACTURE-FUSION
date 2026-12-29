#pragma once

#include "ff/picture.h"

#include <stop_token>

namespace ff {

/// Lo que sabe un render de cada punto, con la primera fila arriba.
struct RenderLayers {
    int width = 0, height = 0;
    std::vector<Vec3> color;   ///< Cantidad de luz, con grano.
    std::vector<Vec3> albedo;  ///< Color de la superficie, de 0 a 1.
    std::vector<Vec3> normal;  ///< Hacia dónde mira.
};

/// Quita el grano de un render con una red neuronal. Lanza std::runtime_error si
/// falta el modelo o si se interrumpe.
std::vector<Vec3> cleanRender(const RenderLayers& layers, std::stop_token stop = {});

/// Agranda una imagen 2 o 4 veces con los bordes nítidos. Lanza lo mismo.
Picture upscaled(const Picture& picture, int times, std::stop_token stop = {});

}  // namespace ff
