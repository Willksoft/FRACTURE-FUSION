#pragma once

#include "ff/math.h"

#include <array>
#include <cstdint>
#include <vector>

namespace ff {

struct Ray {
    Vec3 origin = Vec3::Zero(), direction = Vec3::UnitZ();
    float maxT = std::numeric_limits<float>::max();
};

struct RayHit {
    float t = std::numeric_limits<float>::max();
    int32_t triangle = -1;
    float u = 0, v = 0;  ///< Peso del segundo y del tercer vértice.
    explicit operator bool() const { return triangle >= 0; }
};

/// Árbol de cajas para lanzar rayos contra una malla de triángulos.
class Bvh {
public:
    Bvh() = default;
    Bvh(const std::vector<Vec3>& points, const std::vector<std::array<int, 3>>& triangles);

    bool empty() const { return tris_.empty(); }
    /// Primer choque del rayo, por cualquiera de las dos caras.
    RayHit closest(const Ray& ray) const;
    /// Cierto si hay algo entre el origen y `maxT`.
    bool blocked(const Ray& ray) const;

private:
    struct Node {
        Vec3 lo, hi;
        int32_t first = 0;  ///< Primer triángulo de una hoja, o segundo hijo de una rama.
        int32_t count = 0;  ///< 0 en las ramas; el primer hijo es el nodo siguiente.
    };
    struct Tri {
        Vec3 a, ab, ac;
        int32_t id;
    };
    template <bool kAny>
    RayHit trace(const Ray& ray) const;

    std::vector<Node> nodes_;
    std::vector<Tri> tris_;
};

}  // namespace ff
