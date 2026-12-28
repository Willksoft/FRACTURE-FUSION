#include "fluid/grid.h"

#include "ff/mesh_ops.h"

#include <numeric>

namespace ff::fluid {

Grid<uint8_t> voxelize(const Geometry& g, const Domain& d) {
    Grid<uint8_t> out(d.nx, d.ny, d.nz);
    const auto mark = [&](const Vec3& cell) {
        const int i = int(std::floor(cell.x())), j = int(std::floor(cell.y())), k = int(std::floor(cell.z()));
        if (d.holds(i, j, k)) out(i, j, k) = 1;
    };
    if (g.primCount() == 0) {
        const auto* size = g.points.find<float>(attr::size);
        for (size_t p = 0; p < g.pointCount(); ++p) {
            const Vec3 c = d.toCells(g.positions()[p]);
            mark(c);
            const float r = size ? std::min((*size)[p] / d.h / 2, 32.f) : 0;
            if (r < 0.5f) continue;
            for (int k = int(std::floor(c.z() - r)); k <= int(c.z() + r); ++k)
                for (int j = int(std::floor(c.y() - r)); j <= int(c.y() + r); ++j)
                    for (int i = int(std::floor(c.x() - r)); i <= int(c.x() + r); ++i)
                        if (d.holds(i, j, k) && (Vec3(float(i), float(j), float(k)).array() + 0.5f - c.array()).matrix().norm() <= r)
                            out(i, j, k) = 1;
        }
        return out;
    }
    const TriMesh mesh = triangulate(g);
    if (!isClosed(mesh.tris)) {
        for (const auto& t : mesh.tris) {
            const Vec3 a = d.toCells(g.positions()[size_t(t[0])]), b = d.toCells(g.positions()[size_t(t[1])]),
                       c = d.toCells(g.positions()[size_t(t[2])]);
            const int n = std::clamp(int(2 * std::max({(b - a).norm(), (c - a).norm(), (c - b).norm()})) + 1, 1, 2000);
            for (int i = 0; i <= n; ++i)
                for (int j = 0; i + j <= n; ++j) mark(a + (b - a) * (float(i) / float(n)) + (c - a) * (float(j) / float(n)));
        }
        return out;
    }
    // Se cruza la malla con una vertical por el centro de cada columna. Está
    // dentro lo que tiene más entradas que salidas por debajo; así también
    // cuentan bien las piezas que se tocan o se solapan.
    struct Crossing {
        float y;
        int sign;
    };
    std::vector<std::vector<Crossing>> columns(size_t(d.nx) * size_t(d.nz));
    // Un desplazamiento mínimo evita pasar justo por una arista.
    const double shiftX = 0.5 + 1.7e-4, shiftZ = 0.5 + 2.3e-4;
    const Vec3d origin = d.origin.cast<double>();
    for (const auto& t : mesh.tris) {
        const Vec3d a = (mesh.points[size_t(t[0])] - origin) / d.h, b = (mesh.points[size_t(t[1])] - origin) / d.h,
                    c = (mesh.points[size_t(t[2])] - origin) / d.h;
        const double area = (b.x() - a.x()) * (c.z() - a.z()) - (c.x() - a.x()) * (b.z() - a.z());
        if (area == 0) continue;
        const int i0 = std::max(int(std::ceil(std::min({a.x(), b.x(), c.x()}) - shiftX)), 0),
                  i1 = std::min(int(std::floor(std::max({a.x(), b.x(), c.x()}) - shiftX)), d.nx - 1),
                  k0 = std::max(int(std::ceil(std::min({a.z(), b.z(), c.z()}) - shiftZ)), 0),
                  k1 = std::min(int(std::floor(std::max({a.z(), b.z(), c.z()}) - shiftZ)), d.nz - 1);
        for (int k = k0; k <= k1; ++k)
            for (int i = i0; i <= i1; ++i) {
                const double x = i + shiftX, z = k + shiftZ;
                const double u = ((x - a.x()) * (c.z() - a.z()) - (c.x() - a.x()) * (z - a.z())) / area;
                const double v = ((b.x() - a.x()) * (z - a.z()) - (x - a.x()) * (b.z() - a.z())) / area;
                if (u < 0 || v < 0 || u + v > 1) continue;
                columns[size_t(i) + size_t(d.nx) * size_t(k)].push_back(
                    {float(a.y() + u * (b.y() - a.y()) + v * (c.y() - a.y())), area > 0 ? 1 : -1});
            }
    }
    // El signo de «entrar» depende del sentido de las caras: abajo miran hacia abajo.
    parallelFor(size_t(d.nz), 1, [&](size_t k) {
        for (int i = 0; i < d.nx; ++i) {
            auto& list = columns[size_t(i) + size_t(d.nx) * k];
            if (list.empty()) continue;
            std::sort(list.begin(), list.end(), [](const Crossing& p, const Crossing& q) { return p.y < q.y; });
            size_t next = 0;
            int depth = 0;
            for (int j = 0; j < d.ny; ++j) {
                while (next < list.size() && list[next].y <= float(j) + 0.5f) depth += list[next++].sign;
                out(i, j, int(k)) = depth > 0;
            }
        }
    });
    return out;
}

Grid<Vec3> velocityOf(const Geometry& g, const Domain& d, const Grid<uint8_t>& where) {
    Grid<Vec3> out(d.nx, d.ny, d.nz, Vec3::Zero());
    const auto* v = g.points.find<Vec3>(attr::velocity);
    if (!v) return out;
    Grid<int> count(d.nx, d.ny, d.nz);
    for (size_t p = 0; p < v->size(); ++p) {
        const Vec3 c = d.toCells(g.positions()[p]);
        const int i = int(std::floor(c.x())), j = int(std::floor(c.y())), k = int(std::floor(c.z()));
        // La superficie puede caer en la celda de al lado de la que está dentro.
        for (int n = 0; n < 27; ++n) {
            const int x = i + n % 3 - 1, y = j + n / 3 % 3 - 1, z = k + n / 9 - 1;
            if (!d.holds(x, y, z) || !where(x, y, z)) continue;
            out(x, y, z) += (*v)[p];
            ++count(x, y, z);
        }
    }
    std::vector<size_t> front;
    for (size_t i = 0; i < out.data.size(); ++i)
        if (count.data[i]) {
            out.data[i] /= float(count.data[i]);
            front.push_back(i);
        }
    // El interior toma la velocidad de la superficie más cercana.
    for (size_t at = 0; at < front.size(); ++at) {
        const size_t n = front[at];
        const int i = int(n % size_t(d.nx)), j = int(n / size_t(d.nx) % size_t(d.ny)), k = int(n / (size_t(d.nx) * size_t(d.ny)));
        const int steps[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& s : steps) {
            const int x = i + s[0], y = j + s[1], z = k + s[2];
            if (!d.holds(x, y, z) || !where(x, y, z) || count(x, y, z)) continue;
            count(x, y, z) = 1;
            out(x, y, z) = out.data[n];
            front.push_back(out.index(x, y, z));
        }
    }
    return out;
}

float Velocity::maximum() const {
    float result = 0;
    for (const Field& f : axis) {
        std::vector<float> layers(size_t(f.nz), 0);
        parallelFor(size_t(f.nz), 1, [&](size_t k) {
            const size_t layer = size_t(f.nx) * size_t(f.ny);
            for (size_t i = k * layer; i < (k + 1) * layer; ++i) layers[k] = std::max(layers[k], std::abs(f.data[i]));
        });
        result = std::max(result, *std::max_element(layers.begin(), layers.end()));
    }
    return result;
}

Geometry surfaceOf(const Field& f, const Vec3& origin, float spacing) {
    const auto border = [&](int i, int j, int k) {
        return i == 0 || j == 0 || k == 0 || i == f.nx - 1 || j == f.ny - 1 || k == f.nz - 1;
    };
    const auto value = [&](int i, int j, int k) {
        const float v = f(i, j, k);
        return border(i, j, k) ? std::max(v, spacing * 0.01f) : v;
    };
    // Un vértice en cada cubo que corta la superficie, en el centro de sus cortes.
    const int cx = f.nx - 1, cy = f.ny - 1, cz = f.nz - 1;
    if (cx < 1 || cy < 1 || cz < 1) return {};
    std::vector<std::vector<std::pair<size_t, Vec3>>> layers(static_cast<size_t>(cz));
    Grid<int32_t> vertex(cx, cy, cz, -1);
    parallelFor(size_t(cz), 1, [&](size_t layer) {
        const int k = int(layer);
        for (int j = 0; j < cy; ++j)
            for (int i = 0; i < cx; ++i) {
                float corner[8];
                int inside = 0;
                for (int c = 0; c < 8; ++c) {
                    corner[c] = value(i + (c & 1), j + (c >> 1 & 1), k + (c >> 2));
                    inside += corner[c] < 0;
                }
                if (inside == 0 || inside == 8) continue;
                Vec3 sum = Vec3::Zero();
                int cuts = 0;
                for (int c = 0; c < 8; ++c)
                    for (int a = 0; a < 3; ++a) {
                        const int e = c | 1 << a;
                        if (e == c || (corner[c] < 0) == (corner[e] < 0)) continue;
                        Vec3 p(float(c & 1), float(c >> 1 & 1), float(c >> 2));
                        p[a] = corner[c] / (corner[c] - corner[e]);
                        sum += p;
                        ++cuts;
                    }
                layers[layer].emplace_back(vertex.index(i, j, k),
                                           origin + (Vec3(float(i), float(j), float(k)) + sum / float(cuts)) * spacing);
            }
    });
    std::vector<Vec3> points;
    for (const auto& layer : layers)
        for (const auto& [cell, p] : layer) {
            vertex.data[cell] = int32_t(points.size());
            points.push_back(p);
        }
    // Una cara por cada arista de la rejilla que cruza la superficie.
    std::vector<int32_t> starts{0}, vertices;
    for (int k = 0; k < f.nz; ++k)
        for (int j = 0; j < f.ny; ++j)
            for (int i = 0; i < f.nx; ++i) {
                const bool here = value(i, j, k) < 0;
                for (int a = 0; a < 3; ++a) {
                    const std::array<int, 3> n{i + (a == 0), j + (a == 1), k + (a == 2)};
                    if (n[0] >= f.nx || n[1] >= f.ny || n[2] >= f.nz || here == (value(n[0], n[1], n[2]) < 0)) continue;
                    const int b = (a + 1) % 3, c = (a + 2) % 3;
                    std::array<int32_t, 4> quad;
                    const int around[4][2] = {{-1, -1}, {0, -1}, {0, 0}, {-1, 0}};
                    for (size_t q = 0; q < 4; ++q) {
                        std::array<int, 3> cell{i, j, k};
                        cell[size_t(b)] += around[q][0];
                        cell[size_t(c)] += around[q][1];
                        quad[q] = vertex(cell[0], cell[1], cell[2]);
                    }
                    if (!here) std::swap(quad[1], quad[3]);
                    vertices.insert(vertices.end(), quad.begin(), quad.end());
                    starts.push_back(int32_t(vertices.size()));
                }
            }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

}  // namespace ff::fluid
