#pragma once

#include "ff/picture.h"

#include <stop_token>
#include <string_view>

namespace ff {

/// Desenfoque suave (gaussiano). `radius` va en píxeles. Fuera de la imagen se
/// repite el borde. Si se interrumpe, el resultado no sirve.
std::vector<Vec4> blurred(const Picture& picture, float radius, const std::stop_token& stop);

/// Desenfoque de objetivo: crece con la distancia al foco. Necesita `depth`.
std::vector<Vec4> focused(const Picture& picture, float distance, float range, float radius, const std::stop_token& stop);

/// Imagen de otro tamaño en la que cada punto `p` toma el color que había en
/// `matrix * p + offset`, en píxeles. Donde no había imagen queda transparente.
Picture resampled(const Picture& picture, int width, int height, const Eigen::Matrix2f& matrix, const Vec2& offset, const std::stop_token& stop);

/// Opacidad de un texto centrado en `center`, en píxeles. `size` es la altura de
/// la letra. `align` va de 0, izquierda, a 1, derecha.
std::vector<float> drawText(std::string_view utf8, int width, int height, const Vec2& center, float size, float align);

}  // namespace ff
