// Dibujar una malla sin perspectiva, en el procesador.
#pragma once

#include "ff/likeness.h"
#include "ff/mesh_ops.h"

namespace ff::image3d {

/// Cámara sin perspectiva: el punto (x, y) de la imagen mira a
/// `right·(left + (x + 0,5)·step) + up·(top - (y + 0,5)·step)`.
struct Ortho {
    Vec3 right = Vec3::UnitX(), up = Vec3::UnitY(), toward = Vec3::UnitZ();  ///< `toward`, hacia quien mira.
    float left = 0, top = 0, step = 1;
    int width = 1, height = 1;

    /// Encuadra una caja. `step` son los metros de cada punto.
    static Ortho around(const Vec3& toward, const Bounds& box, float step, int margin);
    static Ortho around(likeness::View view, const Bounds& box, float step, int margin);
    Vec2 pixel(const Vec3& p) const { return {(p.dot(right) - left) / step - 0.5f, (top - p.dot(up)) / step - 0.5f}; }
};

/// Triángulo más cercano en cada punto.
struct Seen {
    std::vector<int32_t> tri;  ///< -1 si no hay.
    std::vector<float> depth;  ///< Medida sobre `toward`: más, más cerca.
    std::vector<Vec2> weights; ///< Pesos del segundo y del tercer vértice.
};
Seen rasterize(const std::vector<Vec3>& points, const std::vector<Triangle>& tris, const Ortho& camera);

/// Color de la superficie en cada punto, como se ve en pantalla y sin luces. Negro fuera.
std::vector<Vec3> surfaceColors(const Geometry& geometry, const TriMesh& mesh, const Seen& seen);

}  // namespace ff::image3d
