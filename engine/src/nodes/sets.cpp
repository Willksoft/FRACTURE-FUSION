#include "ff/look.h"
#include "ff/texture.h"
#include "builder.h"
#include "nodes/nodes.h"
#include "surfaces.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace ff::nodes {
namespace {

using surfaces::Kind;

Material plain(const Vec3& color, float roughness, float metal = 0) {
    Material m;
    m.color = color, m.roughness = roughness, m.metal = metal;
    return m;
}

Kind floorKind(const std::string& name) {
    if (name == "tiles") return Kind::Tiles;
    if (name == "carpet") return Kind::Carpet;
    if (name == "concrete") return Kind::Concrete;
    return Kind::Planks;
}

Geometry room(CookContext& c) {
    const float w = float(c.getFloat("width")), d = float(c.getFloat("depth")), h = float(c.getFloat("height")), t = 0.15f;
    Builder b;
    const Kind floor = floorKind(c.getString("floor"));
    const Material ground = surfaces::make(floor, c.getVec3("floor_color")), wall = surfaces::make(Kind::Plaster, c.getVec3("wall_color"));
    const Material white = surfaces::make(Kind::Paint, Vec3(0.86f, 0.85f, 0.82f)), ceiling = surfaces::make(Kind::Plaster, Vec3(0.88f, 0.88f, 0.87f));
    const Material metal = plain(Vec3(0.72f, 0.7f, 0.66f), 0.28f, 1);
    const float x = w / 2, z = d / 2, wallMeters = surfaces::metersOf(Kind::Plaster);
    b.box({-x - t, -0.1f, -z - t}, {x + t, 0, z + t}, ground, surfaces::metersOf(floor), 0);
    if (c.getBool("ceiling")) b.box({-x - t, h, -z - t}, {x + t, h + 0.1f, z + t}, ceiling, wallMeters, 0);

    /// Pared a lo largo de X o Z, con huecos {desde, hasta, abajo, arriba}.
    struct Hole {
        float from, to, low, high;
    };
    const auto wallAlong = [&](int axis, float from, float to, float inner, float outer, std::vector<Hole> holes) {
        std::sort(holes.begin(), holes.end(), [](const Hole& a, const Hole& q) { return a.from < q.from; });
        const auto piece = [&](float a, float e, float low, float high, const Material& m, float meters, float in, float out, float round) {
            if (e - a < 1e-3f || high - low < 1e-3f) return;
            const float n0 = std::min(in, out), n1 = std::max(in, out);
            if (axis == 0) b.box({a, low, n0}, {e, high, n1}, m, meters, round);
            else b.box({n0, low, a}, {n1, high, e}, m, meters, round);
        };
        const float into = inner > outer ? 1.f : -1.f;  // hacia dentro de la habitación
        float at = from;
        for (const Hole& o : holes) {
            piece(at, o.from, 0, h, wall, wallMeters, inner, outer, 0);
            piece(o.from, o.to, 0, o.low, wall, wallMeters, inner, outer, 0);
            piece(o.from, o.to, o.high, h, wall, wallMeters, inner, outer, 0);
            // Marco.
            const float f = 0.07f, front = inner + into * 0.015f;
            piece(o.from - f, o.from, std::max(0.f, o.low - f), o.high + f, white, 1, front, inner, 0.004f);
            piece(o.to, o.to + f, std::max(0.f, o.low - f), o.high + f, white, 1, front, inner, 0.004f);
            piece(o.from, o.to, o.high, o.high + f, white, 1, front, inner, 0.004f);
            if (o.low > 0.05f) {
                piece(o.from - f, o.to + f, o.low - 0.035f, o.low, white, 1, inner + into * 0.09f, outer, 0.006f);  // repisa
                const float mid = (o.from + o.to) / 2, rail = 0.03f, deep = (inner + outer) / 2;
                const float in = deep + 0.02f, out = deep - 0.02f;
                for (const auto& [a, e, lo, hi] : {std::array{o.from, o.to, o.low, o.low + 0.05f}, {o.from, o.to, o.high - 0.05f, o.high}, {o.from, o.from + 0.05f, o.low, o.high},
                                                   {o.to - 0.05f, o.to, o.low, o.high}, {mid - rail, mid + rail, o.low, o.high}})
                    piece(a, e, lo, hi, white, 1, in, out, 0.004f);
            } else {
                // Hoja de la puerta, con dos cuarterones y su tirador.
                const float leaf = inner - into * 0.05f, back = inner - into * 0.09f;
                piece(o.from, o.to, 0.005f, o.high, white, 1, leaf, back, 0.003f);
                for (const auto& [lo, hi] : {std::pair{0.15f, 0.9f}, {1.05f, o.high - 0.15f}}) piece(o.from + 0.13f, o.to - 0.13f, lo, hi, white, 1, leaf + into * 0.012f, leaf, 0.01f);
                piece(o.to - 0.16f, o.to - 0.05f, 0.99f, 1.01f, metal, 1, leaf + into * 0.055f, leaf + into * 0.035f, 0.009f);
                piece(o.to - 0.075f, o.to - 0.05f, 0.985f, 1.015f, metal, 1, leaf + into * 0.045f, leaf, 0.009f);
            }
            at = o.to;
        }
        piece(at, to, 0, h, wall, wallMeters, inner, outer, 0);
        // Rodapié.
        float s = from;
        const auto skirting = [&](float a, float e) { piece(a, e, 0, 0.09f, white, 1, inner + into * 0.014f, inner, 0.004f); };
        for (const Hole& o : holes)
            if (o.low < 0.05f) skirting(s, o.from - 0.07f), s = o.to + 0.07f;
        skirting(s, to);
    };
    const auto windows = [&](int count, float length) {
        std::vector<Hole> holes;
        const float each = length / float(std::max(count, 1)), wide = std::min(1.5f, each * 0.7f);
        for (int i = 0; i < count; ++i) {
            const float at = -length / 2 + each * (float(i) + 0.5f);
            holes.push_back({at - wide / 2, at + wide / 2, 0.85f, std::min(h - 0.25f, 2.25f)});
        }
        return holes;
    };
    std::vector<Hole> right;
    if (c.getBool("door")) right.push_back({z - 1.6f, z - 0.75f, 0, std::min(2.05f, h - 0.1f)});
    wallAlong(0, -x - t, x + t, -z, -z - t, windows(c.getInt("back_windows"), w));
    wallAlong(2, -z, z, -x, -x - t, windows(c.getInt("windows"), d));
    wallAlong(2, -z, z, x, x + t, std::move(right));
    if (c.getBool("front")) wallAlong(0, -x - t, x + t, z, z + t, {});
    return std::move(b.out);
}

/// Muebles con el centro en el suelo, mirando hacia +Z.
Geometry furniture(CookContext& c) {
    const std::string& kind = c.getString("kind");
    const Vec3 color = c.getVec3("color");
    const Material wood = surfaces::make(Kind::Wood, c.getVec3("wood")), cloth = surfaces::make(c.getBool("leather") ? Kind::Leather : Kind::Fabric, color);
    const Material steel = plain(Vec3(0.62f, 0.62f, 0.63f), 0.3f, 1), black = plain(Vec3(0.03f, 0.03f, 0.035f), 0.35f);
    const float clothMeters = surfaces::metersOf(c.getBool("leather") ? Kind::Leather : Kind::Fabric), woodMeters = surfaces::metersOf(Kind::Wood);
    Builder b;
    const auto fourLegs = [&](float x, float z, float height, float thick) {
        for (float sx : {-1.f, 1.f})
            for (float sz : {-1.f, 1.f}) b.leg({sx * x, 0, sz * z}, height, thick, wood);
    };
    if (kind == "sofa" || kind == "armchair") {
        const float w = kind == "sofa" ? 2.1f : 0.95f, d = 0.92f, arm = 0.17f;
        const int seats = kind == "sofa" ? 3 : 1;
        fourLegs(w / 2 - 0.1f, d / 2 - 0.1f, 0.13f, 0.05f);
        b.box({-w / 2, 0.12f, -d / 2}, {w / 2, 0.3f, d / 2 - 0.02f}, cloth, clothMeters, 0.03f);
        b.box({-w / 2 + 0.02f, 0.28f, -d / 2}, {w / 2 - 0.02f, 0.82f, -d / 2 + 0.17f}, cloth, clothMeters, 0.05f);
        for (float s : {-1.f, 1.f}) b.box({s > 0 ? w / 2 - arm : -w / 2, 0.14f, -d / 2 + 0.01f}, {s > 0 ? w / 2 : -w / 2 + arm, 0.6f, d / 2}, cloth, clothMeters, 0.05f);
        const float inner = (w - 2 * arm) / float(seats);
        for (int i = 0; i < seats; ++i) {
            const float x0 = -w / 2 + arm + inner * float(i) + 0.004f, x1 = x0 + inner - 0.008f;
            b.cushion({x0, 0.29f, -d / 2 + 0.15f}, {x1, 0.44f, d / 2 + 0.01f}, cloth, clothMeters);
            b.cushion({x0 + 0.01f, 0.44f, -d / 2 + 0.14f}, {x1 - 0.01f, 0.86f, -d / 2 + 0.34f}, cloth, clothMeters, 0.25f);
        }
    } else if (kind == "chair" || kind == "stool") {
        const float seat = kind == "stool" ? 0.72f : 0.44f;
        fourLegs(0.18f, 0.18f, seat, 0.042f);
        b.box({-0.22f, seat, -0.22f}, {0.22f, seat + 0.03f, 0.22f}, wood, woodMeters, 0.012f);
        if (kind == "chair") {
            for (float s : {-1.f, 1.f}) b.box({s * 0.19f - 0.017f, seat, -0.225f}, {s * 0.19f + 0.017f, 0.92f, -0.19f}, wood, woodMeters, 0.012f);
            for (float y : {0.6f, 0.72f, 0.84f}) b.box({-0.19f, y, -0.218f}, {0.19f, y + 0.065f, -0.198f}, wood, woodMeters, 0.008f);
            b.cushion({-0.2f, seat + 0.025f, -0.2f}, {0.2f, seat + 0.06f, 0.2f}, cloth, clothMeters);
        } else
            b.box({-0.17f, 0.24f, -0.014f}, {0.17f, 0.265f, 0.014f}, wood, woodMeters, 0.008f);
    } else if (kind == "table" || kind == "coffee_table" || kind == "desk") {
        const Vec3 s = kind == "table" ? Vec3(1.6f, 0.75f, 0.85f) : kind == "desk" ? Vec3(1.4f, 0.74f, 0.7f) : Vec3(1.1f, 0.4f, 0.6f);
        b.box({-s.x() / 2, s.y() - 0.035f, -s.z() / 2}, {s.x() / 2, s.y(), s.z() / 2}, wood, woodMeters, 0.008f);
        for (float sz : {-1.f, 1.f}) b.box({-s.x() / 2 + 0.08f, s.y() - 0.11f, sz * (s.z() / 2 - 0.07f) - 0.01f}, {s.x() / 2 - 0.08f, s.y() - 0.034f, sz * (s.z() / 2 - 0.07f) + 0.01f}, wood, woodMeters);
        fourLegs(s.x() / 2 - 0.08f, s.z() / 2 - 0.08f, s.y() - 0.034f, 0.06f);
        if (kind == "desk") {
            b.box({s.x() / 2 - 0.48f, 0.24f, -s.z() / 2 + 0.03f}, {s.x() / 2 - 0.05f, s.y() - 0.034f, s.z() / 2 - 0.05f}, wood, woodMeters);
            for (float y : {0.26f, 0.42f, 0.57f}) {
                b.box({s.x() / 2 - 0.47f, y, s.z() / 2 - 0.05f}, {s.x() / 2 - 0.06f, y + 0.13f, s.z() / 2 - 0.035f}, wood, woodMeters);
                b.box({s.x() / 2 - 0.31f, y + 0.06f, s.z() / 2 - 0.036f}, {s.x() / 2 - 0.22f, y + 0.072f, s.z() / 2 - 0.015f}, steel, 1, 0.004f);
            }
        }
    } else if (kind == "bed") {
        const Material linen = surfaces::make(Kind::Fabric, Vec3(0.86f, 0.85f, 0.82f));
        b.box({-0.85f, 0.12f, -1.05f}, {0.85f, 0.32f, 1.03f}, wood, woodMeters, 0.012f);
        b.box({-0.88f, 0, -1.1f}, {0.88f, 1.05f, -1.04f}, wood, woodMeters, 0.015f);
        fourLegs(0.8f, 0.95f, 0.13f, 0.07f);
        b.cushion({-0.82f, 0.31f, -1.02f}, {0.82f, 0.54f, 1.01f}, linen, 0.35f, 0.04f);
        b.cushion({-0.87f, 0.4f, -0.45f}, {0.87f, 0.6f, 1.05f}, cloth, clothMeters, 0.08f);
        for (float s : {-1.f, 1.f}) b.cushion({s * 0.4f - 0.33f, 0.52f, -1.0f}, {s * 0.4f + 0.33f, 0.68f, -0.6f}, linen, 0.35f, 0.3f);
    } else if (kind == "shelf") {
        const float w = 1.0f, h = 2.0f, d = 0.32f;
        for (float s : {-1.f, 1.f}) b.box({s > 0 ? w / 2 - 0.025f : -w / 2, 0, -d / 2}, {s > 0 ? w / 2 : -w / 2 + 0.025f, h, d / 2}, wood, woodMeters);
        b.box({-w / 2 + 0.025f, 0.02f, -d / 2}, {w / 2 - 0.025f, h - 0.02f, -d / 2 + 0.008f}, wood, woodMeters, 0);
        const auto chance = [](int i) { return float((uint32_t(i) * 2654435761u >> 8) & 0xffff) / 65535.f; };
        int book = c.getInt("seed") * 997 + 1;
        for (int row = 0; row < 6; ++row) {
            const float y = 0.06f + float(row) * 0.376f;
            b.box({-w / 2 + 0.024f, y, -d / 2}, {w / 2 - 0.024f, y + 0.022f, d / 2 - 0.004f}, wood, woodMeters, 0.002f);
            if (row == 5) break;
            float x = -w / 2 + 0.04f;
            const float full = w * (0.55f + 0.4f * chance(book + 71));
            while (x < -w / 2 + full) {
                ++book;
                const float thick = 0.016f + 0.03f * chance(book), tall = 0.18f + 0.12f * chance(book + 31), deep = 0.13f + 0.08f * chance(book + 57);
                if (x + thick > w / 2 - 0.04f) break;
                const float hue = chance(book + 13);
                const Vec3 cover = hue < 0.25f ? Vec3(0.42f, 0.13f, 0.1f) : hue < 0.45f ? Vec3(0.13f, 0.2f, 0.32f) : hue < 0.6f ? Vec3(0.16f, 0.27f, 0.18f) : hue < 0.8f ? Vec3(0.66f, 0.6f, 0.47f) : Vec3(0.13f, 0.12f, 0.12f);
                b.box({x, y + 0.022f, d / 2 - 0.05f - deep}, {x + thick, y + 0.022f + tall, d / 2 - 0.05f}, plain(cover * (0.8f + 0.4f * chance(book + 3)), 0.62f), 1, 0.003f);
                x += thick + 0.0015f;
            }
        }
    } else if (kind == "lamp") {
        const float h = 1.55f;
        b.turned({0, 0, 0}, {{0.14f, 0}, {0.14f, 0.012f}, {0.13f, 0.02f}, {0.012f, 0.03f}, {0.01f, h - 0.1f}, {0.012f, h - 0.09f}}, black, 1);
        Material shade = surfaces::make(Kind::Fabric, Vec3(0.95f, 0.87f, 0.72f));
        shade.emission = float(c.getFloat("light")) * 0.35f;
        std::vector<Vec2> profile{{0.205f, h - 0.13f}, {0.15f, h + 0.13f}, {0.147f, h + 0.13f}, {0.2f, h - 0.13f}};
        b.turned({0, 0, 0}, {profile[0], profile[1]}, shade, 0.35f);
        Material bulb = plain(Vec3(1, 0.82f, 0.6f), 0.5f);
        bulb.emission = float(c.getFloat("light")) * 6;
        b.turned({0, h - 0.175f, 0}, {{0.012f, 0}, {0.045f, 0.012f}, {0.05f, 0.03f}, {0.03f, 0.043f}, {0.01f, 0.044f}}, bulb, 1, 24);
    } else if (kind == "rug") {
        b.box({-1.2f, 0, -0.85f}, {1.2f, 0.012f, 0.85f}, surfaces::make(Kind::Carpet, color), surfaces::metersOf(Kind::Carpet), 0.004f);
        b.box({-1.12f, 0.004f, -0.77f}, {1.12f, 0.0135f, 0.77f}, surfaces::make(Kind::Carpet, color * 0.72f + Vec3::Constant(0.2f)), surfaces::metersOf(Kind::Carpet), 0.004f);
    } else if (kind == "counter") {
        const float w = 2.6f, d = 0.65f;
        const Material front = surfaces::make(Kind::Paint, color);
        b.box({-w / 2, 0.1f, -d / 2}, {w / 2, 0.88f, d / 2 - 0.03f}, front, 1, 0.004f);
        b.box({-w / 2 + 0.03f, 0, -d / 2}, {w / 2 - 0.03f, 0.1f, d / 2 - 0.09f}, black, 1, 0);
        b.box({-w / 2 - 0.02f, 0.88f, -d / 2}, {w / 2 + 0.02f, 0.92f, d / 2 + 0.01f}, surfaces::make(Kind::Tiles, Vec3(0.75f, 0.74f, 0.72f)), 3.1f, 0.006f);
        for (int i = 0; i < 4; ++i) {
            const float x0 = -w / 2 + 0.02f + float(i) * (w - 0.04f) / 4;
            b.box({x0 + 0.006f, 0.13f, d / 2 - 0.03f}, {x0 + (w - 0.04f) / 4 - 0.006f, 0.86f, d / 2 - 0.01f}, front, 1, 0.004f);
            b.box({x0 + 0.2f, 0.78f, d / 2 - 0.011f}, {x0 + 0.44f, 0.792f, d / 2 + 0.018f}, steel, 1, 0.005f);
        }
    } else if (kind == "screen") {
        b.box({-0.62f, 0.55f, -0.02f}, {0.62f, 1.26f, 0.02f}, black, 1, 0.006f);
        Material glow = plain(Vec3(0.5f, 0.66f, 0.9f), 0.15f);
        glow.emission = float(c.getFloat("light")) * 0.5f;
        b.box({-0.605f, 0.565f, 0.018f}, {0.605f, 1.245f, 0.022f}, glow, 1, 0);
        b.box({-0.8f, 0, -0.2f}, {0.8f, 0.45f, 0.2f}, wood, woodMeters, 0.006f);
        b.box({-0.2f, 0.45f, -0.1f}, {0.2f, 0.46f, 0.1f}, black, 1, 0.004f);
        b.box({-0.03f, 0.455f, -0.02f}, {0.03f, 0.58f, 0.015f}, black, 1, 0.004f);
    } else if (kind == "picture") {
        b.box({-0.4f, 1.25f, 0}, {0.4f, 1.85f, 0.03f}, wood, woodMeters, 0.005f);
        b.box({-0.36f, 1.29f, 0.028f}, {0.36f, 1.81f, 0.032f}, surfaces::make(Kind::Plaster, color), 1, 0);
    } else if (kind == "plant") {
        b.turned({0, 0, 0}, {{0.13f, 0}, {0.18f, 0.3f}, {0.19f, 0.31f}, {0.17f, 0.31f}, {0.165f, 0.27f}}, surfaces::make(Kind::Concrete, Vec3(0.75f, 0.7f, 0.63f)), 0.8f);
        b.turned({0, 0.26f, 0}, {{0.165f, 0}, {0.165f, 0.01f}}, plain(Vec3(0.12f, 0.08f, 0.05f), 1), 1);
        const auto chance = [](int i) { return float((uint32_t(i) * 2654435761u >> 8) & 0xffff) / 65535.f; };
        std::vector<Vec3> points;
        std::vector<int32_t> starts{0}, vertices;
        for (int leaf = 0; leaf < 34; ++leaf) {
            const int key = leaf * 7 + c.getInt("seed") * 101;
            const float around = float(leaf) * 2.399963f, reach = 0.18f + 0.35f * chance(key), rise = 0.45f + 0.75f * chance(key + 1), wide = 0.035f + 0.03f * chance(key + 2);
            const Vec3 dir(std::cos(around), 0, std::sin(around)), side(-dir.z(), 0, dir.x());
            const int first = int(points.size()), steps = 9;
            for (int i = 0; i <= steps; ++i) {
                const float s = float(i) / float(steps);
                const Vec3 mid = Vec3(0, 0.27f, 0) + dir * (reach * s * s + 0.04f) + Vec3(0, rise * (s - 0.42f * s * s * s), 0);
                const float half = i < 4 ? 0.004f : wide * std::sin(float(kPi) * (s - 0.36f) / 0.64f) + 0.002f;
                points.push_back(mid - side * half + Vec3(0, half * 0.35f, 0));
                points.push_back(mid);
                points.push_back(mid + side * half + Vec3(0, half * 0.35f, 0));
            }
            for (int i = 0; i < steps; ++i)
                for (int k = 0; k < 2; ++k)
                    for (int face = 0; face < 2; ++face) {  // por las dos caras
                        const int a = first + i * 3 + k;
                        const std::array<int32_t, 4> quad = face ? std::array<int32_t, 4>{a, a + 3, a + 4, a + 1} : std::array<int32_t, 4>{a, a + 1, a + 4, a + 3};
                        vertices.insert(vertices.end(), quad.begin(), quad.end());
                        starts.push_back(int32_t(vertices.size()));
                    }
        }
        b.add(Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices)), plain(Vec3(0.13f, 0.31f, 0.1f), 0.42f), 1);
    }
    // A su sitio.
    const float a = float(c.getFloat("turn") * kPi / 180), size = float(c.getFloat("size"));
    const Vec3 at = c.getVec3("position");
    keepRest(b.out);
    for (Vec3& p : b.out.editPositions()) p = at + size * Vec3(p.x() * std::cos(a) + p.z() * std::sin(a), p.y(), p.z() * std::cos(a) - p.x() * std::sin(a));
    return std::move(b.out);
}

}  // namespace

void registerSets(Registry& registry) {
    registry.add({.id = "room", .label = "Habitación", .category = category::cinema,
                  .description = "Suelo, paredes, techo, ventanas y puerta. El centro está en el suelo; las ventanas quedan a la izquierda y la puerta a la derecha. Sin pared delantera, la cámara tiene sitio.",
                  .inputs = {},
                  .params = {ParamSpec::real("width", "Ancho (m)", 6, 2, 20).limits(1, 200), ParamSpec::real("depth", "Fondo (m)", 5, 2, 20).limits(2, 200),
                             ParamSpec::real("height", "Alto (m)", 2.7, 2, 6).limits(1, 50), ParamSpec::integer("windows", "Ventanas a la izquierda", 2, 0, 4).limits(0, 20),
                             ParamSpec::integer("back_windows", "Ventanas al fondo", 0, 0, 4).limits(0, 20), ParamSpec::boolean("door", "Puerta", true),
                             ParamSpec::boolean("front", "Pared delantera", false).tip("Ciérrala si la cámara está dentro: la luz queda más real."), ParamSpec::boolean("ceiling", "Techo", true),
                             ParamSpec::choice("floor", "Suelo", {{"planks", "Tarima"}, {"tiles", "Baldosa"}, {"carpet", "Moqueta"}, {"concrete", "Cemento"}}),
                             ParamSpec::vector("floor_color", "Color del suelo", Vec3(0.62f, 0.44f, 0.29f), 0, 1).limits(0, 1),
                             ParamSpec::vector("wall_color", "Color de las paredes", Vec3(0.78f, 0.75f, 0.69f), 0, 1).limits(0, 1)},
                  .cook = room});
    registry.add({.id = "furniture", .label = "Mueble", .category = category::cinema,
                  .description = "Muebles de tamaño real, listos para usar. Miran hacia delante (+Z).",
                  .inputs = {},
                  .params = {ParamSpec::choice("kind", "Mueble", {{"sofa", "Sofá"}, {"armchair", "Sillón"}, {"chair", "Silla"}, {"stool", "Taburete"}, {"table", "Mesa"}, {"coffee_table", "Mesa baja"},
                                                                  {"desk", "Escritorio"}, {"bed", "Cama"}, {"shelf", "Estantería con libros"}, {"lamp", "Lámpara de pie"}, {"rug", "Alfombra"},
                                                                  {"counter", "Encimera o barra"}, {"screen", "Televisor"}, {"picture", "Cuadro"}, {"plant", "Planta"}}),
                             ParamSpec::vector("position", "Posición", Vec3(0, 0, 0), -5, 5), ParamSpec::real("turn", "Giro (grados)", 0, -180, 180),
                             ParamSpec::real("size", "Tamaño", 1, 0.5, 2).limits(0.01, 100), ParamSpec::vector("color", "Color de la tela", Vec3(0.24f, 0.33f, 0.36f), 0, 1).limits(0, 1),
                             ParamSpec::vector("wood", "Color de la madera", Vec3(0.5f, 0.32f, 0.19f), 0, 1).limits(0, 1), ParamSpec::boolean("leather", "Piel en vez de tela", false),
                             ParamSpec::real("light", "Luz", 1, 0, 5).limits(0, 1000).tip("De las lámparas y las pantallas."), ParamSpec::integer("seed", "Variante", 0, 0, 20).limits(0, 1000000)},
                  .cook = furniture});
}

}  // namespace ff::nodes
