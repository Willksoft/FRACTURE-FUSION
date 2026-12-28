#pragma once

#include "ff/bvh.h"
#include "ff/geometry.h"

namespace ff {

/// Busca lo más cercano a un sitio: puntos sueltos o el lugar exacto de una superficie.
class Nearest {
public:
    explicit Nearest(const Geometry& geometry);

    /// Punto más cercano, o -1 si no hay ninguno a menos de `radius`.
    int32_t point(const Vec3& p, float radius = std::numeric_limits<float>::infinity()) const;
    /// Puntos a menos de `radius`, de menor a mayor índice.
    std::vector<int32_t> pointsWithin(const Vec3& p, float radius) const;

    struct Surface {
        Vec3 position = Vec3::Zero();
        int32_t prim = -1;                   ///< Cara, o -1 si no hay caras.
        std::array<int32_t, 3> points{};     ///< Puntos del triángulo más cercano.
        Vec3 weights = Vec3::Zero();         ///< Peso de cada uno.
    };
    Surface surface(const Vec3& p) const;

private:
    std::vector<Vec3> points_;
    std::vector<std::array<int32_t, 3>> tris_;
    std::vector<int32_t> sourcePrim_;
    BoxTree pointTree_, triTree_;
};

/// Pesos de `a`, `b` y `c` en el lugar del triángulo más cercano a `p`.
Vec3 closestOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c);

}  // namespace ff
