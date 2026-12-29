#pragma once

#include "ff/look.h"
#include "ff/texture.h"

#include <memory>
#include <vector>

namespace ff {

/// Fotografía que rodea la escena, preparada para la vista rápida: una imagen para
/// verla de fondo y otra con la luz que recibe una superficie según hacia dónde mira.
/// El centro queda hacia -Z. Vacío si la escena no usa ninguna. Mientras no cambie, devuelve las mismas.
std::vector<std::shared_ptr<const Texture>> panoramaOf(const SceneSettings& scene);

}  // namespace ff
