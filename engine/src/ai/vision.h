// Lo que ven los modelos de IA en una foto: el objeto principal y qué está más cerca.
#pragma once

#include "ff/picture.h"

#include <algorithm>
#include <stop_token>

namespace ff::ai {

/// Color como se ve en pantalla, de 0 a 1 y sin la opacidad.
inline Vec3 seen(const Vec4& c) {
    return (c.head<3>() / std::max(c.w(), 1e-6f)).cwiseMax(0.f).cwiseMin(1.f).array().pow(1 / 2.2f);
}

/// Cuánto pertenece cada punto al objeto principal, de 0 a 1. `confidence` recibe lo
/// segura que está la IA. Lanza std::runtime_error si se interrumpe o falta el modelo.
std::vector<float> objectMask(const Picture& in, bool refine, std::stop_token stop = {}, float* confidence = nullptr);

/// Cercanía de cada punto, de 0 (lo más lejano) a 1. Lanza lo mismo.
std::vector<float> closeness(const Picture& in, bool refine, std::stop_token stop = {});

}  // namespace ff::ai
