// Construye objetos a partir de piezas sencillas con los cantos redondeados y su material.
#pragma once

#include "ff/look.h"
#include "ff/texture.h"

#include <array>
#include <cmath>

namespace ff {

/// Va juntando piezas con su material.
class Builder {
public:
    /// Caja con los cantos redondeados, apoyada donde diga su esquina inferior.
    void box(const Vec3& lo, const Vec3& hi, const Material& m, float meters, float round = 0.004f) {
        const Vec3 size = hi - lo;
        const float r = std::min(round, 0.49f * size.minCoeff());
        add(rounded(lo, hi, r), m, meters);
    }
    /// Cojín: caja muy redondeada y un poco abombada.
    void cushion(const Vec3& lo, const Vec3& hi, const Material& m, float meters, float puff = 0.12f) {
        const Vec3 size = hi - lo, middle = (hi + lo) / 2;
        Geometry g = rounded(lo, hi, 0.42f * size.minCoeff(), 5, 7);
        for (Vec3& p : g.editPositions()) {
            const Vec3 q = (p - middle).cwiseQuotient(size / 2);
            for (int a = 0; a < 3; ++a) {
                const int b = (a + 1) % 3, d = (a + 2) % 3;
                p[a] += q[a] * puff * size.minCoeff() * (1 - q[b] * q[b]) * (1 - q[d] * q[d]);
            }
        }
        add(std::move(g), m, meters);
    }
    /// Perfil (radio, altura) girado alrededor de un eje vertical.
    void turned(const Vec3& base, const std::vector<Vec2>& profile, const Material& m, float meters, int sides = 40) {
        std::vector<Vec3> points;
        std::vector<int32_t> starts{0}, vertices;
        for (const Vec2& p : profile)
            for (int s = 0; s < sides; ++s) {
                const float a = 2 * float(kPi) * float(s) / float(sides);
                points.push_back(base + Vec3(p.x() * std::cos(a), p.y(), -p.x() * std::sin(a)));
            }
        const auto at = [&](size_t ring, int s) { return int32_t(ring) * sides + s % sides; };
        for (size_t r = 0; r + 1 < profile.size(); ++r)
            for (int s = 0; s < sides; ++s) {
                for (int32_t v : {at(r, s), at(r, s + 1), at(r + 1, s + 1), at(r + 1, s)}) vertices.push_back(v);
                starts.push_back(int32_t(vertices.size()));
            }
        for (int s = sides; s-- > 0;) vertices.push_back(at(0, s));
        starts.push_back(int32_t(vertices.size()));
        for (int s = 0; s < sides; ++s) vertices.push_back(at(profile.size() - 1, s));
        starts.push_back(int32_t(vertices.size()));
        add(Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices)), m, meters);
    }
    void leg(const Vec3& foot, float height, float thick, const Material& m) {
        turned(foot, {{thick * 0.36f, 0}, {thick * 0.5f, height}}, m, 0.6f, 20);
    }
    void add(Geometry g, const Material& m, float meters) {
        ProjectionOptions map;
        map.width = map.height = meters;
        setMaterial(g, m, "all");
        projectTexture(g, map);
        out.append(g);
    }
    Geometry out;

    /// Tubo que sigue unos puntos con curvas suaves.
    void tube(const std::vector<Vec3>& through, float radius, const Material& m, float meters, int sides = 14);

private:
    static Geometry rounded(const Vec3& lo, const Vec3& hi, float r, int steps = 2, int flat = 1) {
        // Se reparte una rejilla por las seis caras y se empujan los bordes hacia un cuarto de círculo.
        std::array<std::vector<float>, 3> cuts;
        for (int a = 0; a < 3; ++a) {
            for (int i = 0; i <= steps; ++i) cuts[size_t(a)].push_back(lo[a] + r * (1 - std::cos(float(kPi) / 2 * float(i) / float(steps))));
            for (int i = 1; i < flat; ++i) cuts[size_t(a)].push_back(lo[a] + r + (hi[a] - lo[a] - 2 * r) * float(i) / float(flat));
            for (int i = steps; i >= 0; --i) cuts[size_t(a)].push_back(hi[a] - r * (1 - std::cos(float(kPi) / 2 * float(i) / float(steps))));
        }
        std::vector<Vec3> points;
        std::vector<int32_t> starts{0}, vertices;
        const std::array<int, 3> n = {int(cuts[0].size()), int(cuts[1].size()), int(cuts[2].size())};
        std::vector<int32_t> known(size_t(n[0]) * size_t(n[1]) * size_t(n[2]), -1);
        const auto point = [&](const std::array<int, 3>& i) {
            int32_t& id = known[(size_t(i[2]) * size_t(n[1]) + size_t(i[1])) * size_t(n[0]) + size_t(i[0])];
            if (id >= 0) return id;
            Vec3 p(cuts[0][size_t(i[0])], cuts[1][size_t(i[1])], cuts[2][size_t(i[2])]);
            const Vec3 core = p.cwiseMax(lo + Vec3::Constant(r)).cwiseMin(hi - Vec3::Constant(r));
            // En los cantos la distancia al núcleo es justo el radio.
            if (const Vec3 d = p - core; d.norm() > 1e-9f) p = core + d.normalized() * r;
            id = int32_t(points.size());
            points.push_back(p);
            return id;
        };
        for (int axis = 0; axis < 3; ++axis)
            for (int side = 0; side < 2; ++side) {
                const int u = side ? (axis + 1) % 3 : (axis + 2) % 3, v = side ? (axis + 2) % 3 : (axis + 1) % 3;
                for (int j = 0; j + 1 < n[size_t(v)]; ++j)
                    for (int i = 0; i + 1 < n[size_t(u)]; ++i) {
                        for (const auto& [di, dj] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                            std::array<int, 3> at{};
                            at[size_t(axis)] = side ? n[size_t(axis)] - 1 : 0;
                            at[size_t(u)] = i + di, at[size_t(v)] = j + dj;
                            vertices.push_back(point(at));
                        }
                        starts.push_back(int32_t(vertices.size()));
                    }
            }
        return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
    }
};

}  // namespace ff
