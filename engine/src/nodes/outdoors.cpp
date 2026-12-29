#include "builder.h"
#include "ff/look.h"
#include "ff/texture.h"
#include "nodes/nodes.h"
#include "surfaces.h"

#include <cmath>
#include <random>

namespace ff::nodes {
namespace {

using surfaces::Kind;

/// Números repetibles en cualquier compilador.
struct Luck {
    std::mt19937 engine;
    float operator()(float lo, float hi) { return lo + (hi - lo) * float(engine() >> 8) / float(1 << 24); }
};

Material plain(const Vec3& color, float roughness, float metal = 0) {
    Material m;
    m.color = color, m.roughness = roughness, m.metal = metal;
    return m;
}

float hash(int x, int z, uint32_t seed) {
    uint32_t h = seed * 374761393u + uint32_t(x) * 668265263u + uint32_t(z) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) >> 8) / float(1 << 24);
}
float smooth(float x, float z, uint32_t seed) {
    const float fx = std::floor(x), fz = std::floor(z), u = x - fx, v = z - fz, a = u * u * (3 - 2 * u), b = v * v * (3 - 2 * v);
    const int i = int(fx), j = int(fz);
    return (hash(i, j, seed) * (1 - a) + hash(i + 1, j, seed) * a) * (1 - b) + (hash(i, j + 1, seed) * (1 - a) + hash(i + 1, j + 1, seed) * a) * b;
}
float hills(float x, float z, uint32_t seed) { return smooth(x, z, seed) * 0.55f + smooth(x * 2.1f, z * 2.1f, seed + 1) * 0.28f + smooth(x * 4.3f, z * 4.3f, seed + 2) * 0.17f; }

/// Terreno: rejilla más fina cerca del centro.
template <class Height>
Geometry ground(float half, int n, const Height& height) {
    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    const auto along = [&](int i) {
        const float t = float(i) / float(n) * 2 - 1;
        return half * t * (0.12f + 0.88f * t * t);
    };
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) points.emplace_back(along(i), height(along(i), along(j)), along(j));
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const int32_t a = j * (n + 1) + i;
            for (const int32_t v : {a, a + n + 1, a + n + 2, a + 1}) vertices.push_back(v);
            starts.push_back(int32_t(vertices.size()));
        }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

/// Muchas hojas o briznas en una sola malla.
struct Leaves {
    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    void blade(const Vec3& foot, const Vec3& tip, const Vec3& side) {
        const auto n = int32_t(points.size());
        points.push_back(foot - side), points.push_back(foot + side), points.push_back(tip);
        for (const int32_t v : {n, n + 1, n + 2}) vertices.push_back(v);
        starts.push_back(int32_t(vertices.size()));
    }
    void leaf(const Vec3& at, const Vec3& along, const Vec3& side) {
        const auto n = int32_t(points.size());
        points.push_back(at), points.push_back(at + along * 0.5f + side), points.push_back(at + along), points.push_back(at + along * 0.5f - side);
        for (const int32_t v : {n, n + 1, n + 2, n + 3}) vertices.push_back(v);
        starts.push_back(int32_t(vertices.size()));
    }
    void into(Geometry& out, const Material& m) {
        if (points.empty()) return;
        Geometry g = Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
        setMaterial(g, m, "all");
        out.append(g);
    }
};

void tree(Builder& b, Leaves& leaves, const Vec3& foot, float height, Luck& luck, const Material& bark, int count) {
    const float thick = height * 0.022f;
    const Vec3 lean(luck(-0.05f, 0.05f) * height, 0, luck(-0.05f, 0.05f) * height);
    const Vec3 fork = foot + Vec3(0, height * 0.42f, 0) + lean * 0.4f;
    b.turned(foot - Vec3(0, 0.1f, 0), {{thick * 2.1f, 0}, {thick * 1.35f, height * 0.05f}, {thick * 1.15f, height * 0.2f}}, bark, 0.8f, 12);
    b.tube({foot, foot + Vec3(0, height * 0.2f, 0), fork}, thick, bark, 0.8f, 9);
    std::vector<Vec3> tips;
    for (int i = 0; i < 7; ++i) {
        const float a = float(i) * 2.4f + luck(-0.4f, 0.4f), out = height * luck(0.14f, 0.3f), up = height * luck(0.18f, 0.5f);
        const Vec3 tip = fork + Vec3(std::cos(a) * out, up, std::sin(a) * out) + lean;
        b.tube({fork - Vec3(0, height * 0.05f, 0), fork + (tip - fork) * 0.5f + Vec3(0, -height * 0.02f, 0), tip}, thick * 0.4f, bark, 0.8f, 6);
        tips.push_back(tip), tips.push_back(fork + (tip - fork) * 0.65f);
    }
    for (int i = 0; i < count; ++i) {
        // Las hojas se agrupan alrededor de las ramas, más por fuera que por dentro.
        const Vec3& center = tips[size_t(i) % tips.size()];
        const float a = luck(0, 2 * float(kPi)), y = luck(-1, 1), r = height * 0.145f * std::cbrt(luck(0.15f, 1)), k = std::sqrt(1 - y * y);
        const Vec3 way(k * std::cos(a), y * 0.75f, k * std::sin(a));
        const float size = luck(0.1f, 0.18f) * std::max(1.f, height / 7) * (count < 3000 ? 1.45f : 1.f);  // de lejos bastan menos y mayores
        const Vec3 along = (way * 0.5f + Vec3(luck(-1, 1), luck(-0.9f, 0.3f), luck(-1, 1))).normalized() * size;
        const Vec3 side = along.cross(Vec3(luck(-1, 1), luck(-1, 1), luck(-1, 1))).normalized() * size * 0.3f;
        leaves.leaf(center + way * r, along, side);
    }
}

/// Fachada mirando a +Z, con ventanas, cornisas y un bajo con escaparate o portal.
void facade(Builder& b, float x0, float x1, float z, int floors, Luck& luck, bool night) {
    static const Vec3 kWalls[] = {{0.62f, 0.47f, 0.34f}, {0.66f, 0.6f, 0.5f}, {0.5f, 0.32f, 0.26f}, {0.6f, 0.62f, 0.6f}, {0.7f, 0.56f, 0.34f}};
    const Material wall = surfaces::make(Kind::Plaster, kWalls[int(luck(0, 4.99f))]), stone = surfaces::make(Kind::Concrete, Vec3(0.55f, 0.52f, 0.47f));
    const Material frame = plain(Vec3(0.86f, 0.84f, 0.8f), 0.5f), iron = plain(Vec3(0.03f, 0.03f, 0.035f), 0.4f, 0.8f), wood = surfaces::make(Kind::Wood, Vec3(0.2f, 0.12f, 0.08f));
    Material dark = plain(Vec3(0.02f, 0.025f, 0.03f), 0.04f);
    dark.metal = 0;
    Material lit = plain(Vec3(0.9f, 0.7f, 0.45f), 0.3f);
    lit.emission = 2.2f;
    const float base = 3.6f, tall = 3.1f, top = base + tall * float(floors), depth = 4, wallMeters = surfaces::metersOf(Kind::Plaster), stoneMeters = surfaces::metersOf(Kind::Concrete);
    b.box({x0, base, z - depth}, {x1, top, z}, wall, wallMeters, 0.01f);
    b.box({x0, 0, z - depth}, {x1, base, z - 0.35f}, stone, stoneMeters, 0.01f);
    b.box({x0 - 0.05f, base - 0.18f, z - 0.4f}, {x1 + 0.05f, base + 0.06f, z + 0.14f}, stone, stoneMeters, 0.02f);
    b.box({x0 - 0.1f, top - 0.1f, z - depth}, {x1 + 0.1f, top + 0.22f, z + 0.35f}, stone, stoneMeters, 0.03f);
    b.box({x0 - 0.03f, top - 0.42f, z - 0.1f}, {x1 + 0.03f, top - 0.32f, z + 0.12f}, stone, stoneMeters, 0.02f);
    const float width = x1 - x0;
    const int columns = std::max(2, int(width / 2.1f));
    const float step = width / float(columns);
    // Bajo: pilares, y entre ellos escaparates y un portal.
    const int door = int(luck(0, float(columns) - 0.01f));
    for (int i = 0; i <= columns; ++i) {
        const float x = std::clamp(x0 + step * float(i), x0 + 0.2f, x1 - 0.2f);
        b.box({x - 0.2f, 0, z - 0.4f}, {x + 0.2f, base - 0.18f, z}, stone, stoneMeters, 0.015f);
    }
    for (int i = 0; i < columns; ++i) {
        const float a = x0 + step * float(i) + 0.2f, e = x0 + step * float(i + 1) - 0.2f;
        if (i == door) {
            b.box({a, 0, z - 0.36f}, {e, base - 0.18f, z - 0.26f}, wood, 1.2f, 0.01f);
            for (int k = 0; k < 2; ++k)
                for (int q = 0; q < 3; ++q) {
                    const float m = (a + e) / 2, l = k ? m + 0.04f : a + 0.1f, r = k ? e - 0.1f : m - 0.04f;
                    b.box({l, 0.2f + 1.05f * float(q), z - 0.27f}, {r, 1.1f + 1.05f * float(q), z - 0.235f}, wood, 1.2f, 0.015f);
                }
            b.turned({(a + e) / 2 + 0.1f, 1.05f, z - 0.22f}, {{0.001f, 0}, {0.03f, 0.01f}, {0.03f, 0.04f}, {0.001f, 0.05f}}, plain(Vec3(0.8f, 0.6f, 0.25f), 0.25f, 1), 1, 14);
        } else {
            const bool open = night && luck(0, 1) < 0.6f;
            b.box({a, 0, z - 0.36f}, {e, 0.55f, z - 0.2f}, wood, 1.2f, 0.01f);
            b.box({a, 0.55f, z - 0.36f}, {e, 2.75f, z - 0.3f}, open ? lit : dark, 2, 0);
            b.box({a, 2.75f, z - 0.36f}, {e, base - 0.18f, z - 0.2f}, wood, 1.2f, 0.01f);
            for (const float x : {a, (a + e) / 2 - 0.025f, e - 0.05f}) b.box({x, 0.55f, z - 0.31f}, {x + 0.05f, 2.75f, z - 0.24f}, wood, 1.2f, 0.005f);
        }
    }
    for (int f = 0; f < floors; ++f)
        for (int i = 0; i < columns; ++i) {
            const float m = x0 + step * (float(i) + 0.5f), lo = base + tall * float(f) + 0.45f, hi = lo + 2.05f, w = 0.52f;
            const bool on = night && luck(0, 1) < 0.3f;
            b.box({m - w, lo, z - 0.02f}, {m + w, hi, z + 0.012f}, on ? lit : dark, 2, 0);
            // Marco, junquillos y molduras.
            for (const float x : {m - w - 0.02f, m - 0.03f, m + w - 0.05f}) b.box({x, lo, z}, {x + 0.07f, hi, z + 0.05f}, frame, 1, 0.006f);
            for (const float y : {lo, lo + 1.35f, hi - 0.07f}) b.box({m - w, y, z}, {m + w, y + 0.07f, z + 0.045f}, frame, 1, 0.006f);
            b.box({m - w - 0.16f, lo - 0.1f, z - 0.02f}, {m - w - 0.02f, hi + 0.15f, z + 0.06f}, stone, stoneMeters, 0.01f);
            b.box({m + w + 0.02f, lo - 0.1f, z - 0.02f}, {m + w + 0.16f, hi + 0.15f, z + 0.06f}, stone, stoneMeters, 0.01f);
            b.box({m - w - 0.22f, hi + 0.05f, z - 0.02f}, {m + w + 0.22f, hi + 0.22f, z + 0.13f}, stone, stoneMeters, 0.015f);
            if (f == 0 || (f + i) % 3 == 0) {
                // Balcón de hierro.
                b.box({m - w - 0.3f, lo - 0.16f, z}, {m + w + 0.3f, lo - 0.04f, z + 0.55f}, stone, stoneMeters, 0.015f);
                b.box({m - w - 0.27f, lo + 0.9f, z + 0.48f}, {m + w + 0.27f, lo + 0.94f, z + 0.52f}, iron, 1, 0.008f);
                for (float x = m - w - 0.26f; x <= m + w + 0.27f; x += 0.115f) b.box({x - 0.008f, lo - 0.04f, z + 0.49f}, {x + 0.008f, lo + 0.91f, z + 0.506f}, iron, 1, 0.003f);
            } else
                b.box({m - w - 0.2f, lo - 0.12f, z - 0.02f}, {m + w + 0.2f, lo, z + 0.12f}, stone, stoneMeters, 0.012f);
        }
}

Geometry street(uint32_t seed, bool night) {
    Builder b;
    Luck luck{std::mt19937(seed)};
    const Material asphalt = surfaces::make(Kind::Concrete, Vec3(0.09f, 0.09f, 0.095f)), slab = surfaces::make(Kind::Tiles, Vec3(0.44f, 0.42f, 0.39f)), kerb = surfaces::make(Kind::Concrete, Vec3(0.5f, 0.49f, 0.46f));
    const Material iron = plain(Vec3(0.03f, 0.035f, 0.035f), 0.42f, 0.7f), white = plain(Vec3(0.7f, 0.7f, 0.68f), 0.7f);
    // La acera donde se actúa llega hasta z = 2,6; detrás, las casas; delante, la calzada.
    b.box({-40, -0.2f, -3}, {40, 0, 2.6f}, slab, surfaces::metersOf(Kind::Tiles), 0);
    b.box({-40, -0.2f, 2.6f}, {40, 0.01f, 2.78f}, kerb, 1.4f, 0.015f);
    b.box({-40, -0.4f, 2.78f}, {40, -0.13f, 12}, asphalt, 3, 0);
    b.box({-40, -0.2f, 12}, {40, 0, 16}, slab, surfaces::metersOf(Kind::Tiles), 0);
    for (float x = -38; x < 38; x += 4) b.box({x, -0.14f, 7.3f}, {x + 1.8f, -0.126f, 7.42f}, white, 1, 0);
    for (float x = -33; x < 30;) {
        const float wide = luck(6.5f, 9.5f);
        facade(b, x, x + wide - 0.02f, -3, int(luck(2, 4.99f)), luck, night);
        x += wide;
    }
    Material bulb = plain(Vec3(1, 0.78f, 0.5f), 0.4f);
    bulb.emission = night ? 45.f : 0.5f;
    const Material bark = surfaces::make(Kind::Wood, Vec3(0.2f, 0.15f, 0.11f));
    Leaves leaves;
    for (int i = -3; i <= 3; ++i) {
        const float x = float(i) * 7.5f + 3.6f;
        b.turned({x, 0, 2.1f}, {{0.15f, 0}, {0.15f, 0.12f}, {0.09f, 0.2f}, {0.085f, 0.7f}, {0.06f, 0.78f}, {0.05f, 3.6f}, {0.1f, 3.64f}, {0.1f, 3.7f}}, iron, 1, 20);
        b.turned({x, 3.72f, 2.1f}, {{0.07f, 0}, {0.13f, 0.12f}, {0.16f, 0.3f}, {0.13f, 0.42f}}, bulb, 1, 20);
        b.turned({x, 4.14f, 2.1f}, {{0.2f, 0}, {0.17f, 0.05f}, {0.06f, 0.17f}, {0.02f, 0.27f}}, iron, 1, 20);
        if (i % 2 == 0) tree(b, leaves, {x + 3.7f, 0, 2.0f}, luck(5.5f, 7), luck, bark, 4500);
    }
    leaves.into(b.out, plain(Vec3(0.13f, 0.22f, 0.055f), 0.6f));
    return std::move(b.out);
}

Geometry park(uint32_t seed) {
    Builder b;
    Luck luck{std::mt19937(seed)};
    const auto path = [](float x, float z) { return std::abs(z - 0.35f - 0.5f * std::sin(x * 0.18f)) < 1.55f; };
    const auto height = [&](float x, float z) {
        const float away = std::clamp((std::hypot(x, z - 1) - 6) / 25, 0.f, 1.f);
        return (hills(x * 0.09f, z * 0.09f, seed) - 0.4f) * 4.5f * away - (path(x, z) ? 0.f : -0.03f);
    };
    Material soil = surfaces::make(Kind::Carpet, Vec3(0.13f, 0.17f, 0.06f)), sand = surfaces::make(Kind::Concrete, Vec3(0.52f, 0.42f, 0.3f));
    b.add(ground(55, 130, height), soil, 1.5f);
    // Camino de tierra, un poco por encima.
    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    for (int i = 0; i <= 160; ++i) {
        const float x = -40 + float(i) * 0.5f, z = 0.35f + 0.5f * std::sin(x * 0.18f);
        for (int k = 0; k < 5; ++k) {
            const float zz = z + (float(k) - 2) * 0.75f + (hash(i, k, seed) - 0.5f) * 0.12f;
            points.emplace_back(x, height(x, z) + (k == 0 || k == 4 ? 0.01f : 0.045f), zz);
        }
    }
    for (int32_t i = 0; i < 160; ++i)
        for (int32_t k = 0; k < 4; ++k) {
            for (const int32_t v : {i * 5 + k, i * 5 + k + 1, i * 5 + k + 6, i * 5 + k + 5}) vertices.push_back(v);
            starts.push_back(int32_t(vertices.size()));
        }
    b.add(Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices)), sand, 2.5f);
    Leaves grass, dry, leaves, far;
    for (int i = 0; i < 90000; ++i) {
        const float r = 1.3f + 16 * std::pow(luck(0, 1), 1.4f), a = luck(0, 2 * float(kPi)), x = r * std::cos(a) * 1.3f, z = r * std::sin(a) - 1;
        if (std::abs(z - 0.35f - 0.5f * std::sin(x * 0.18f)) < 1.5f + luck(-0.1f, 0.25f)) continue;
        const float tall = luck(0.05f, 0.14f) * (0.6f + smooth(x * 0.7f, z * 0.7f, seed + 9)), way = luck(0, 2 * float(kPi));
        const Vec3 foot(x, height(x, z) - 0.01f, z), bend(luck(-0.05f, 0.05f), tall, luck(-0.05f, 0.05f)), side(std::cos(way) * 0.0045f, 0, std::sin(way) * 0.0045f);
        (i % 7 == 0 ? dry : grass).blade(foot, foot + bend, side);
    }
    const Material bark = surfaces::make(Kind::Wood, Vec3(0.17f, 0.125f, 0.09f));
    int made = 0;
    for (int i = 0; i < 400 && made < 34; ++i) {
        const float x = luck(-34, 34), z = luck(-34, 22);
        // Ni delante de la cámara ni encima de las personas.
        if (std::abs(z) < 3.2f || (z > 0 && std::abs(x) < 6 + z * 0.8f)) continue;
        const float d = std::hypot(x, z);
        tree(b, d < 18 ? leaves : far, {x, height(x, z), z}, luck(6, 11), luck, bark, d < 18 ? 6000 : 2600);
        ++made;
    }
    grass.into(b.out, plain(Vec3(0.12f, 0.21f, 0.045f), 0.65f));
    dry.into(b.out, plain(Vec3(0.33f, 0.3f, 0.13f), 0.7f));
    leaves.into(b.out, plain(Vec3(0.12f, 0.2f, 0.045f), 0.55f));
    far.into(b.out, plain(Vec3(0.1f, 0.17f, 0.055f), 0.65f));
    return std::move(b.out);
}

Geometry sandy(uint32_t seed, bool sea, double seconds) {
    Builder b;
    const auto height = [&](float x, float z) {
        const float ripple = 0.012f * std::sin((z + 0.6f * smooth(x * 0.5f, z * 0.5f, seed)) * 24 + 2.5f * smooth(x * 0.7f, z * 0.3f, seed + 4)) * std::clamp(2.2f - std::hypot(x, z) / 9, 0.f, 1.f);
        if (sea) {
            // La arena baja hacia el agua, que está al fondo.
            const float slope = z < -3 ? (z + 3) * 0.055f : 0;
            return std::max(slope, -3.f) + (hills(x * 0.35f, z * 0.35f, seed) - 0.45f) * 0.12f + (z < -5 ? 0 : ripple * 0.5f) + (z > 8 ? (z - 8) * 0.07f * hills(x * 0.1f, z * 0.1f, seed + 7) : 0);
        }
        const float away = std::clamp((std::hypot(x, z - 1) - 5) / 22, 0.f, 1.f), dune = std::abs(std::sin(x * 0.045f + z * 0.1f + 2.4f * smooth(x * 0.03f, z * 0.03f, seed)));
        return ((1 - dune) * 7.5f + hills(x * 0.1f, z * 0.1f, seed) * 1.2f) * away * away + ripple - 0.02f;
    };
    b.add(ground(sea ? 90.f : 160.f, 300, height), surfaces::make(Kind::Concrete, sea ? Vec3(0.66f, 0.55f, 0.4f) : Vec3(0.68f, 0.45f, 0.26f)), 1.7f);
    if (sea) {
        const float t = float(seconds);
        const auto wave = [&](float x, float z) {
            const float shore = std::clamp((-z - 6) / 14, 0.f, 1.f), bend = 1.3f * smooth(x * 0.06f, 0.5f, seed + 3);
            float y = 0;
            for (const auto& [k, speed, size, tilt] : {std::array{0.55f, 1.5f, 0.11f, 0.04f}, {1.1f, 2.1f, 0.05f, -0.2f}, {2.3f, 3.1f, 0.022f, 0.33f}, {4.9f, 4.4f, 0.009f, -0.5f}}) {
                const float phase = z * k + x * k * tilt + bend - speed * t;
                y += size * (std::pow(0.5f + 0.5f * std::sin(phase), 2.2f) * 2 - 0.7f);
            }
            return -0.42f + y * (0.35f + 0.65f * shore);
        };
        Geometry g = ground(150, 330, [&](float x, float z) { return wave(x, z - 60); });
        for (Vec3& p : g.editPositions()) p.z() -= 60;
        Material water = plain(Vec3(0.02f, 0.085f, 0.1f), 0.06f);
        b.add(std::move(g), water, 5);
    }
    return std::move(b.out);
}

}  // namespace

void registerOutdoors(Registry& registry) {
    registry.add({.id = "outdoors", .label = "Exterior", .category = category::cinema,
                  .description = "Un lugar al aire libre: una calle con casas y farolas, un parque con hierba y árboles, una playa con olas o un desierto. Las personas actúan alrededor del centro y la cámara mira desde delante (+Z).",
                  .inputs = {},
                  .params = {ParamSpec::choice("kind", "Lugar", {{"street", "Calle"}, {"park", "Parque o bosque"}, {"beach", "Playa"}, {"desert", "Desierto"}}),
                             ParamSpec::integer("seed", "Variación", 1, 1, 100).limits(0, 1000000),
                             ParamSpec::boolean("night", "Luces encendidas", false).tip("En la calle, enciende las farolas y algunas ventanas.")},
                  .cook = [](CookContext& c) {
                      const std::string& kind = c.getString("kind");
                      const auto seed = uint32_t(c.getInt("seed"));
                      if (kind == "street") return street(seed, c.getBool("night"));
                      if (kind == "park") return park(seed);
                      return sandy(seed, kind == "beach", c.seconds());
                  },
                  .usesTime = [](const ParamMap& p) { return std::get<std::string>(p.at("kind")) == "beach"; }});
}

}  // namespace ff::nodes
