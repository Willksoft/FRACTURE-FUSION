#pragma once

#include "ff/geometry.h"
#include "ff/mesh_ops.h"

#include <vector>

namespace fftest {

using namespace ff;

/// Cubo de lado 1 centrado en el origen, con seis caras cuadradas.
inline Geometry unitCube(Vec3 center = Vec3::Zero(), float size = 1.0f) {
    std::vector<Vec3> p;
    for (int z = 0; z < 2; ++z)
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x)
                p.push_back(center + size * Vec3(x - 0.5f, y - 0.5f, z - 0.5f));
    std::vector<int32_t> verts{0, 2, 3, 1, 4, 5, 7, 6, 0, 1, 5, 4,
                               2, 6, 7, 3, 0, 4, 6, 2, 1, 3, 7, 5};
    return Geometry::fromPolygons(p, {0, 4, 8, 12, 16, 20, 24}, verts);
}

/// Toro alrededor del eje Y: cerrado, no convexo y con un agujero.
inline Geometry torus(int rings = 32, int sides = 16, float major = 1.0f, float minor = 0.4f) {
    std::vector<Vec3> p;
    std::vector<int32_t> starts{0}, verts;
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < sides; ++j) {
            const double a = 2 * kPi * i / rings, b = 2 * kPi * j / sides;
            const double r = major + minor * std::cos(b);
            p.emplace_back(float(r * std::cos(a)), float(minor * std::sin(b)), float(r * std::sin(a)));
        }
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < sides; ++j) {
            const int i1 = (i + 1) % rings, j1 = (j + 1) % sides;
            for (int v : {i * sides + j, i * sides + j1, i1 * sides + j1, i1 * sides + j}) verts.push_back(v);
            starts.push_back(int32_t(verts.size()));
        }
    return Geometry::fromPolygons(p, starts, verts);
}

inline double polygonArea(const std::vector<Vec2d>& pts, const std::vector<Triangle>& tris) {
    double area = 0;
    for (const auto& t : tris) {
        const Vec2d a = pts[t[1]] - pts[t[0]], b = pts[t[2]] - pts[t[0]];
        area += 0.5 * (a.x() * b.y() - a.y() * b.x());
    }
    return area;
}

}  // namespace fftest
