#pragma once

#include "ff/geometry.h"
#include "parallel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ff::fluid {

/// Valores en una rejilla regular. X varía más rápido, luego Y y luego Z.
template <class T>
struct Grid {
    int nx = 0, ny = 0, nz = 0;
    std::vector<T> data;

    Grid() = default;
    Grid(int x, int y, int z, T value = T{}) : nx(x), ny(y), nz(z), data(size_t(x) * size_t(y) * size_t(z), value) {}
    size_t index(int i, int j, int k) const { return size_t(i) + size_t(nx) * (size_t(j) + size_t(ny) * size_t(k)); }
    T& operator()(int i, int j, int k) { return data[index(i, j, k)]; }
    const T& operator()(int i, int j, int k) const { return data[index(i, j, k)]; }
    void fill(T value) { std::fill(data.begin(), data.end(), value); }
};
using Field = Grid<float>;

/// fn(i, j, k) para todas las celdas, por capas y en paralelo.
template <class Fn>
void forEachCell(int nx, int ny, int nz, const Fn& fn) {
    parallelFor(size_t(nz), 1, [&](size_t k) {
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) fn(i, j, int(k));
    });
}

/// Valor interpolado. Fuera de la rejilla repite el del borde.
inline float sample(const Field& f, float x, float y, float z) {
    x = std::clamp(x, 0.f, float(f.nx - 1));
    y = std::clamp(y, 0.f, float(f.ny - 1));
    z = std::clamp(z, 0.f, float(f.nz - 1));
    const int i = std::min(int(x), std::max(f.nx - 2, 0)), j = std::min(int(y), std::max(f.ny - 2, 0)),
              k = std::min(int(z), std::max(f.nz - 2, 0));
    const float a = x - float(i), b = y - float(j), c = z - float(k);
    const size_t dx = f.nx > 1, dy = f.ny > 1 ? size_t(f.nx) : 0, dz = f.nz > 1 ? size_t(f.nx) * size_t(f.ny) : 0;
    const float* p = &f.data[f.index(i, j, k)];
    const auto line = [&](const float* q) { return q[0] + (q[dx] - q[0]) * a; };
    const float low = line(p) + (line(p + dy) - line(p)) * b;
    const float high = line(p + dz) + (line(p + dz + dy) - line(p + dz)) * b;
    return low + (high - low) * c;
}

/// Caja del mundo en la que ocurre un fluido.
struct Domain {
    Vec3 origin = Vec3::Zero();
    float h = 0.1f;  ///< Lado de una celda, en metros.
    int nx = 1, ny = 1, nz = 1;

    /// `resolution` es el número de celdas del lado más largo.
    static Domain make(const Vec3& center, const Vec3& size, int resolution) {
        Domain d;
        const Vec3 s = size.cwiseMax(1e-3f);
        d.h = s.maxCoeff() / float(resolution);
        const auto cells = [&](float length) { return std::max(int(std::ceil(length / d.h - 1e-3f)), 4); };
        d.nx = cells(s.x());
        d.ny = cells(s.y());
        d.nz = cells(s.z());
        d.origin = center - Vec3(float(d.nx), float(d.ny), float(d.nz)) * d.h * 0.5f;
        return d;
    }
    Vec3 toCells(const Vec3& world) const { return (world - origin) / h; }
    Vec3 toWorld(const Vec3& cells) const { return origin + cells * h; }
    bool holds(int i, int j, int k) const { return i >= 0 && j >= 0 && k >= 0 && i < nx && j < ny && k < nz; }
};

/// Celdas cuyo centro queda dentro de la geometría. De una malla abierta se
/// marcan las celdas que toca, y de unos puntos, las que ocupa cada uno.
Grid<uint8_t> voxelize(const Geometry& geometry, const Domain& domain);

/// Velocidad media de los puntos de la geometría en cada celda, en m/s. Se
/// extiende a las celdas de `where` que no tienen ninguno.
Grid<Vec3> velocityOf(const Geometry& geometry, const Domain& domain, const Grid<uint8_t>& where);

enum Cell : uint8_t { kAir = 0, kFluid = 1, kSolid = 2 };

/// Velocidades en las caras de las celdas (rejilla MAC), en m/s.
struct Velocity {
    std::array<Field, 3> axis;

    Velocity() = default;
    explicit Velocity(const Domain& d)
        : axis{Field(d.nx + 1, d.ny, d.nz), Field(d.nx, d.ny + 1, d.nz), Field(d.nx, d.ny, d.nz + 1)} {}

    float component(int a, const Vec3& p) const {
        const float s = 0.5f;
        return a == 0   ? sample(axis[0], p.x(), p.y() - s, p.z() - s)
               : a == 1 ? sample(axis[1], p.x() - s, p.y(), p.z() - s)
                        : sample(axis[2], p.x() - s, p.y() - s, p.z());
    }
    Vec3 at(const Vec3& p) const { return {component(0, p), component(1, p), component(2, p)}; }
    float maximum() const;
};

/// Hace que en las celdas de fluido entre tanto como sale, más `expansion`.
/// `cells` lleva una celda de borde por cada lado, que dice cómo son las
/// paredes. Las caras de las celdas sólidas deben traer ya su velocidad.
/// `expansion` se mide en volumen de celda por paso, en unidades de velocidad.
void project(Velocity& velocity, const Grid<uint8_t>& cells, const Field* expansion = nullptr);

/// Mayor desequilibrio entre lo que entra y lo que sale de una celda de fluido.
float worstDivergence(const Velocity& velocity, const Grid<uint8_t>& cells);

/// Malla cerrada que separa los valores negativos de los demás. Los nodos de la
/// rejilla están en `origin + (i, j, k) * spacing`; los del borde se toman como
/// exteriores.
Geometry surfaceOf(const Field& field, const Vec3& origin, float spacing);

}  // namespace ff::fluid
