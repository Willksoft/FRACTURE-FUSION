#include "ff/look.h"
#include "noise.h"
#include "nodes/nodes.h"
#include "parallel.h"
#include "random.h"

#include <algorithm>
#include <cmath>

namespace ff::nodes {
namespace {

/// Alturas en una rejilla cuadrada, en celdas: así la erosión no depende del tamaño.
struct Heights {
    int n;
    std::vector<float> h;
    explicit Heights(int side) : n(side), h(size_t(side) * size_t(side), 0) {}
    float& at(int x, int z) { return h[size_t(z) * size_t(n) + size_t(x)]; }
    float at(int x, int z) const { return h[size_t(z) * size_t(n) + size_t(x)]; }
};

/// Gotas de lluvia que bajan, arrancan tierra donde corren y la sueltan donde se
/// frenan. Van de una en una: cada una encuentra el cauce de las anteriores.
void erode(CookContext& c, Heights& map, double amount, uint64_t seed) {
    constexpr int kRadius = 3, kSteps = 48;
    struct Brush {
        int x, z;
        float weight;
    };
    std::vector<Brush> brush;
    float total = 0;
    for (int z = -kRadius; z <= kRadius; ++z)
        for (int x = -kRadius; x <= kRadius; ++x)
            if (const float w = float(kRadius) - std::sqrt(float(x * x + z * z)); w > 0) brush.push_back({x, z, w}), total += w;
    for (Brush& b : brush) b.weight /= total;

    // La lluvia trabaja con pendientes suaves: el lado del terreno mide 1.
    for (float& h : map.h) h /= float(map.n);
    const auto drops = size_t(amount * double(map.n) * double(map.n));
    const auto last = float(map.n - 2);
    // Arranca o suelta tierra alrededor de un punto. Lo que cae fuera del borde se pierde.
    // Ni se cava por debajo de `level` ni se rellena por encima: así la lluvia
    // siempre suaviza, por fuerte que sea. Devuelve lo que se ha movido de verdad.
    const auto spread = [&](int cx, int cz, float quantity, float level) {
        float moved = 0;
        for (const Brush& k : brush) {
            const int px = cx + k.x, pz = cz + k.z;
            const float part = quantity * k.weight;
            if (px < 0 || pz < 0 || px >= map.n || pz >= map.n) {
                moved += part;
                continue;
            }
            float& h = map.at(px, pz);
            const float room = level - h, change = part > 0 ? std::clamp(room, 0.f, part) : std::clamp(room, part, 0.f);
            h += change;
            moved += change;
        }
        return moved;
    };
    const auto heightAt = [&](float x, float z) {
        const int ix = int(x), iz = int(z);
        const float u = x - float(ix), v = z - float(iz);
        return map.at(ix, iz) * (1 - u) * (1 - v) + map.at(ix + 1, iz) * u * (1 - v) + map.at(ix, iz + 1) * (1 - u) * v + map.at(ix + 1, iz + 1) * u * v;
    };
    for (size_t i = 0; i < drops; ++i) {
        if (i % 4096 == 0) c.checkCancelled();
        Random random(seed, i);
        float x = float(random.unit()) * last, z = float(random.unit()) * last, dx = 0, dz = 0, speed = 1, water = 1, soil = 0;
        for (int step = 0; step < kSteps; ++step) {
            const int ix = int(x), iz = int(z);
            const float u = x - float(ix), v = z - float(iz);
            const float a = map.at(ix, iz), b = map.at(ix + 1, iz), d = map.at(ix, iz + 1), e = map.at(ix + 1, iz + 1);
            const float gx = (b - a) * (1 - v) + (e - d) * v, gz = (d - a) * (1 - u) + (e - b) * u;
            const float height = a * (1 - u) * (1 - v) + b * u * (1 - v) + d * (1 - u) * v + e * u * v;
            dx = dx * 0.1f - gx * 0.9f;
            dz = dz * 0.1f - gz * 0.9f;
            const float length = std::hypot(dx, dz);
            if (!(length > 1e-9f)) break;
            x += dx / length;
            z += dz / length;
            if (!(x >= 0 && z >= 0 && x < last && z < last)) break;
            const float after = heightAt(x, z);
            const float fall = after - height, capacity = std::max(-fall, 2.f / float(map.n * map.n)) * speed * water * 4;
            if (soil > capacity || fall > 0) {
                const float leave = fall > 0 ? std::min(fall, soil) : (soil - capacity) * 0.3f;
                soil -= spread(ix, iz, leave, std::max(height, after));
            } else {
                const float take = std::min((capacity - soil) * 0.3f, -fall);
                soil -= spread(ix, iz, -take, after);
            }
            speed = std::sqrt(std::max(speed * speed - fall * 4, 0.01f));
            water *= 0.98f;
        }
        // Al secarse deja lo que llevaba.
        if (x >= 0 && z >= 0 && x < last && z < last) spread(int(x), int(z), soil, heightAt(x, z));
    }
    for (float& h : map.h) h *= float(map.n);
}

/// Las laderas más empinadas que `slope` se desmoronan sobre sus vecinas.
void crumble(CookContext& c, Heights& map, float slope, int passes) {
    std::vector<float> change(map.h.size());
    for (int pass = 0; pass < passes; ++pass) {
        c.checkCancelled();
        std::fill(change.begin(), change.end(), 0.f);
        for (int z = 0; z < map.n; ++z)
            for (int x = 0; x < map.n; ++x)
                for (const auto& [ox, oz] : {std::pair{1, 0}, {0, 1}}) {
                    if (x + ox >= map.n || z + oz >= map.n) continue;
                    const float gap = map.at(x, z) - map.at(x + ox, z + oz), extra = std::abs(gap) - slope;
                    if (extra <= 0) continue;
                    const float move = std::copysign(extra * 0.2f, gap);
                    change[size_t(z) * size_t(map.n) + size_t(x)] -= move;
                    change[size_t(z + oz) * size_t(map.n) + size_t(x + ox)] += move;
                }
        for (size_t i = 0; i < change.size(); ++i) map.h[i] += change[i];
    }
}

Geometry terrain(CookContext& c) {
    const int cells = c.getInt("resolution"), n = cells + 1;
    const double size = c.getFloat("size"), height = c.getFloat("height"), detail = c.getFloat("features");
    const int octaves = c.getInt("detail");
    const auto seed = uint64_t(c.getInt("seed"));
    const std::string& style = c.getString("style");
    const Vec3 center = c.getVec3("center");

    Heights map(n);
    parallelFor(size_t(n), 4, [&](size_t z) {
        c.checkCancelled();
        for (int x = 0; x < n; ++x) {
            Vec3d p(double(x) / cells * detail, 0.37, double(z) / cells * detail);
            // Deformar el lugar donde se mira rompe el aspecto regular del ruido.
            const Vec3d warp(fractalNoise(p * 0.8, 3, seed + 11), 0, fractalNoise(p * 0.8, 3, seed + 12));
            p += 0.6 * warp;
            double value = 0;
            if (style == "dunes") {
                const double wave = 0.5 + 0.5 * std::sin(2 * kPi * (p.x() * 0.9 + 0.8 * fractalNoise(p * 0.5, 2, seed)));
                value = wave * wave * (0.6 + 0.4 * fractalNoise(p * 0.6, 2, seed + 1)) + 0.03 * fractalNoise(p * 6, 2, seed + 2);
            } else {
                double weight = 1, amplitude = 1, frequency = 1;
                for (int o = 0; o < octaves; ++o) {
                    double s = fractalNoise(p * frequency, 1, seed + 20 + uint64_t(o));
                    if (style == "mountains") {
                        s = 1 - std::abs(s) * 1.6;
                        s *= s * weight;
                        weight = std::clamp(s * 1.4, 0.0, 1.0);
                    }
                    value += amplitude * s;
                    amplitude *= 0.48;
                    frequency *= 2.03;
                }
                if (style == "mountains") value *= 0.6 + 0.8 * fractalNoise(p * 0.45, 2, seed + 40);
            }
            map.at(x, int(z)) = float(value);
        }
    });
    const auto normalize = [&](float top) {
        const auto [lo, hi] = std::minmax_element(map.h.begin(), map.h.end());
        const float low = *lo, span = std::max(*hi - low, 1e-9f);
        for (float& h : map.h) h = (h - low) / span * top;
    };
    // En unidades de celda: una cuesta de 45 grados sube una celda en cada paso.
    const auto unit = float(size / cells);
    normalize(float(height) / unit);
    if (const double amount = c.getFloat("erosion"); amount > 0) erode(c, map, amount, seed + 99);
    if (const int passes = c.getInt("crumble"); passes > 0) crumble(c, map, float(std::tan(c.getFloat("steepest") * kPi / 180)), passes);

    std::vector<Vec3> points(map.h.size());
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x)
            points[size_t(z) * size_t(n) + size_t(x)] = center + Vec3(float((double(x) / cells - 0.5) * size), map.at(x, z) * unit,
                                                                      float((double(z) / cells - 0.5) * size));
    std::vector<int32_t> starts{0}, vertices;
    starts.reserve(size_t(cells) * size_t(cells) + 1);
    vertices.reserve(size_t(cells) * size_t(cells) * 4);
    for (int z = 0; z < cells; ++z)
        for (int x = 0; x < cells; ++x) {
            const int32_t p = z * n + x;
            vertices.insert(vertices.end(), {p, p + n, p + n + 1, p + 1});
            starts.push_back(int32_t(vertices.size()));
        }
    Geometry g = Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
    if (c.getBool("colors")) {
        setMaterial(g, {Vec3(0.5f, 0.5f, 0.5f), 0.95f}, "all");
        auto& color = g.prims.edit<Vec3>(attr::color);
        const Vec3 low = c.getVec3("low_color"), rock = c.getVec3("rock_color"), snow = c.getVec3("snow_color");
        const auto line = float(c.getFloat("snow_line"));
        parallelFor(color.size(), 4096, [&](size_t f) {
            const auto p = g.prim(f);
            const auto at = [&](size_t k) -> const Vec3& { return g.positions()[size_t(p[k])]; };
            const Vec3 middle = (at(0) + at(2)) / 2, normal = (at(2) - at(0)).cross(at(3) - at(1)).normalized();
            const auto grain = float(fractalNoise(middle.cast<double>() * (24 / size), 4, seed + 5));
            const auto step = [](float a, float b, float v) {
                const float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
                return t * t * (3 - 2 * t);
            };
            const float flat = step(0.62f, 0.86f, normal.y() + 0.12f * grain);
            const float high = step(line - 0.08f, line + 0.08f, (middle.y() - center.y()) / float(std::max(height, 1e-6)) + 0.12f * grain);
            const Vec3 stone = rock * (1 + 0.35f * grain), cover = low * (1 + 0.3f * grain) + (snow - low * (1 + 0.3f * grain)) * high;
            color[f] = (stone + (cover - stone) * flat).cwiseMax(0.f).cwiseMin(1.f);
        });
    }
    return g;
}

}  // namespace

void registerTerrain(Registry& registry) {
    registry.add({.id = "terrain", .label = "Terreno", .category = category::create,
                  .description = "Montañas, colinas o dunas, desgastadas por la lluvia y con roca, hierba y nieve.", .inputs = {},
                  .params = {ParamSpec::choice("style", "Tipo", {{"mountains", "Montañas"}, {"hills", "Colinas"}, {"dunes", "Dunas"}}),
                             ParamSpec::real("size", "Lado", 20, 1, 200).limits(1e-2, 1e6),
                             ParamSpec::real("height", "Altura", 6, 0, 50).limits(0, 1e6),
                             ParamSpec::integer("resolution", "Divisiones", 256, 16, 1024).limits(4, 4096),
                             ParamSpec::real("features", "Cantidad de relieve", 3, 0.5, 10).limits(0.01, 1000),
                             ParamSpec::integer("detail", "Detalle", 8, 1, 10).limits(1, 12),
                             ParamSpec::real("erosion", "Lluvia", 0.5, 0, 3).limits(0, 50),
                             ParamSpec::integer("crumble", "Desprendimientos", 0, 0, 100).limits(0, 5000),
                             ParamSpec::real("steepest", "Ladera más empinada (grados)", 45, 10, 80).limits(0, 89),
                             ParamSpec::vector("center", "Posición", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::boolean("colors", "Colorear", true),
                             ParamSpec::vector("low_color", "Color de lo llano", Vec3(0.30f, 0.38f, 0.16f), 0, 1).limits(0, 1),
                             ParamSpec::vector("rock_color", "Color de la roca", Vec3(0.40f, 0.36f, 0.32f), 0, 1).limits(0, 1),
                             ParamSpec::vector("snow_color", "Color de lo alto", Vec3(0.95f, 0.96f, 0.98f), 0, 1).limits(0, 1),
                             ParamSpec::real("snow_line", "Altura de la nieve", 0.65, 0, 1.2).limits(-10, 10),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9)},
                  .cook = terrain});
}

}  // namespace ff::nodes
