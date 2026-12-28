#include "nodes/nodes.h"

#include <cmath>
#include <unordered_map>

namespace ff::nodes {
namespace {

Geometry makeBox(CookContext& c) {
    const int n = c.getInt("divisions");
    const Vec3 size = c.getVec3("size"), corner = c.getVec3("center") - size * 0.5f;

    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    // Las seis caras comparten los puntos de aristas y esquinas para que la caja quede cerrada.
    std::unordered_map<int64_t, int32_t> known;
    const auto point = [&](const Eigen::Vector3i& lattice) {
        const int64_t key = (int64_t(lattice.z()) * (n + 1) + lattice.y()) * (n + 1) + lattice.x();
        const auto [it, isNew] = known.try_emplace(key, int32_t(points.size()));
        if (isNew) points.push_back(corner + size.cwiseProduct(lattice.cast<float>() / float(n)));
        return it->second;
    };
    for (int axis = 0; axis < 3; ++axis)
        for (int side = 0; side < 2; ++side) {
            c.checkCancelled();
            // u × v apunta hacia +axis; en la cara opuesta se intercambian.
            const int u = side ? (axis + 1) % 3 : (axis + 2) % 3, v = side ? (axis + 2) % 3 : (axis + 1) % 3;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    for (const auto& [di, dj] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                        Eigen::Vector3i lattice;
                        lattice[axis] = side * n;
                        lattice[u] = i + di;
                        lattice[v] = j + dj;
                        vertices.push_back(point(lattice));
                    }
                    starts.push_back(int32_t(vertices.size()));
                }
        }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

Geometry makeSphere(CookContext& c) {
    const int segments = c.getInt("segments"), rings = c.getInt("rings");
    const double radius = c.getFloat("radius");
    const Vec3 center = c.getVec3("center");

    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    points.push_back(center + Vec3(0, float(radius), 0));
    for (int r = 1; r < rings; ++r) {
        const double polar = kPi * r / rings;
        for (int s = 0; s < segments; ++s) {
            const double around = 2 * kPi * s / segments;
            points.push_back(center + (radius * Vec3d(std::sin(polar) * std::cos(around), std::cos(polar),
                                                      -std::sin(polar) * std::sin(around))).cast<float>());
        }
    }
    const auto bottom = int32_t(points.size());
    points.push_back(center - Vec3(0, float(radius), 0));

    const auto at = [&](int ring, int segment) { return int32_t(1 + (ring - 1) * segments + segment % segments); };
    const auto face = [&](std::initializer_list<int32_t> ids) {
        vertices.insert(vertices.end(), ids);
        starts.push_back(int32_t(vertices.size()));
    };
    for (int s = 0; s < segments; ++s) face({0, at(1, s), at(1, s + 1)});
    for (int r = 1; r + 1 < rings; ++r)
        for (int s = 0; s < segments; ++s) face({at(r, s), at(r + 1, s), at(r + 1, s + 1), at(r, s + 1)});
    for (int s = 0; s < segments; ++s) face({at(rings - 1, s), bottom, at(rings - 1, s + 1)});
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

Geometry makeGrid(CookContext& c) {
    const int columns = c.getInt("columns"), rows = c.getInt("rows");
    const Vec3 size(float(c.getFloat("size_x")), 0, float(c.getFloat("size_z"))), center = c.getVec3("center");

    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    for (int z = 0; z <= rows; ++z)
        for (int x = 0; x <= columns; ++x)
            points.push_back(center + size.cwiseProduct(Vec3(float(x) / float(columns) - 0.5f, 0,
                                                             float(z) / float(rows) - 0.5f)));
    const auto at = [&](int x, int z) { return int32_t(z * (columns + 1) + x); };
    for (int z = 0; z < rows; ++z)
        for (int x = 0; x < columns; ++x) {
            vertices.insert(vertices.end(), {at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x + 1, z)});
            starts.push_back(int32_t(vertices.size()));
        }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

Geometry makeCylinder(CookContext& c) {
    const int segments = c.getInt("segments"), rings = c.getInt("rings");
    const double low = c.getFloat("radius"), high = c.getFloat("top_radius"), height = c.getFloat("height");
    const Vec3 center = c.getVec3("center");
    const bool caps = c.getBool("caps");

    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices, first;
    // Un extremo sin radio es un solo punto: la punta de un cono.
    const auto isTip = [&](int r) { return (r == 0 && low == 0) || (r == rings && high == 0); };
    for (int r = 0; r <= rings; ++r) {
        const double t = double(r) / rings, radius = low + (high - low) * t;
        first.push_back(int32_t(points.size()));
        for (int s = 0; s < (isTip(r) ? 1 : segments); ++s) {
            const double around = 2 * kPi * s / segments;
            points.push_back(center + Vec3d(radius * std::cos(around), (t - 0.5) * height, -radius * std::sin(around)).cast<float>());
        }
    }
    const auto at = [&](int r, int s) { return first[size_t(r)] + (isTip(r) ? 0 : s % segments); };
    if (low == 0 && high == 0) throw CookError("Al menos un extremo debe tener radio");
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < segments; ++s) {
            vertices.push_back(at(r, s));
            if (!isTip(r)) vertices.push_back(at(r, s + 1));
            vertices.push_back(at(r + 1, s + 1));
            if (!isTip(r + 1)) vertices.push_back(at(r + 1, s));
            starts.push_back(int32_t(vertices.size()));
        }
    for (int r : {0, rings}) {
        if (!caps || isTip(r)) continue;
        for (int s = 0; s < segments; ++s) vertices.push_back(at(r, r == 0 ? segments - 1 - s : s));
        starts.push_back(int32_t(vertices.size()));
    }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

Geometry makeTorus(CookContext& c) {
    const int segments = c.getInt("segments"), sides = c.getInt("sides");
    const double radius = c.getFloat("radius"), thickness = c.getFloat("thickness");
    const Vec3 center = c.getVec3("center");
    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    for (int i = 0; i < segments; ++i)
        for (int j = 0; j < sides; ++j) {
            const double a = 2 * kPi * i / segments, b = 2 * kPi * j / sides, r = radius + thickness * std::cos(b);
            points.push_back(center + Vec3d(r * std::cos(a), thickness * std::sin(b), r * std::sin(a)).cast<float>());
        }
    for (int i = 0; i < segments; ++i)
        for (int j = 0; j < sides; ++j) {
            const int i1 = (i + 1) % segments, j1 = (j + 1) % sides;
            vertices.insert(vertices.end(), {i * sides + j, i * sides + j1, i1 * sides + j1, i1 * sides + j});
            starts.push_back(int32_t(vertices.size()));
        }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

}  // namespace

void registerPrimitives(Registry& registry) {
    registry.add({.id = "box", .label = "Caja", .category = category::create,
                  .description = "Caja con las caras divididas en cuadrados.", .inputs = {},
                  .params = {ParamSpec::vector("size", "Tamaño", Vec3(1, 1, 1), 0.1, 5).limits(1e-3, 1e5),
                             ParamSpec::vector("center", "Centro", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::integer("divisions", "Divisiones", 1, 1, 50).limits(1, 500)
                                 .tip("Más divisiones dan más detalle al ruido.")},
                  .cook = makeBox, .externalKey = {}});
    registry.add({.id = "sphere", .label = "Esfera", .category = category::create,
                  .description = "Esfera formada por meridianos y paralelos.", .inputs = {},
                  .params = {ParamSpec::real("radius", "Radio", 1, 0.1, 5).limits(1e-3, 1e5),
                             ParamSpec::vector("center", "Centro", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::integer("segments", "Meridianos", 48, 3, 200).limits(3, 2000),
                             ParamSpec::integer("rings", "Paralelos", 24, 2, 100).limits(2, 1000)},
                  .cook = makeSphere, .externalKey = {}});
    registry.add({.id = "grid", .label = "Rejilla", .category = category::create,
                  .description = "Plano horizontal dividido en cuadrados.", .inputs = {},
                  .params = {ParamSpec::real("size_x", "Ancho", 4, 0.1, 20).limits(1e-3, 1e5),
                             ParamSpec::real("size_z", "Fondo", 4, 0.1, 20).limits(1e-3, 1e5),
                             ParamSpec::vector("center", "Centro", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::integer("columns", "Columnas", 10, 1, 200).limits(1, 2000),
                             ParamSpec::integer("rows", "Filas", 10, 1, 200).limits(1, 2000)},
                  .cook = makeGrid, .externalKey = {}});
    registry.add({.id = "cylinder", .label = "Cilindro", .category = category::create,
                  .description = "Cilindro, tubo abierto o cono, si un radio es cero.", .inputs = {},
                  .params = {ParamSpec::real("radius", "Radio de abajo", 0.5, 0, 5).limits(0, 1e5),
                             ParamSpec::real("top_radius", "Radio de arriba", 0.5, 0, 5).limits(0, 1e5),
                             ParamSpec::real("height", "Altura", 1, 0.1, 10).limits(1e-3, 1e5),
                             ParamSpec::vector("center", "Centro", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::integer("segments", "Lados", 32, 3, 128).limits(3, 4000),
                             ParamSpec::integer("rings", "Divisiones de altura", 1, 1, 50).limits(1, 2000),
                             ParamSpec::boolean("caps", "Tapas", true)},
                  .cook = makeCylinder});
    registry.add({.id = "torus", .label = "Rosquilla", .category = category::create,
                  .description = "Anillo cerrado, de sección circular.", .inputs = {},
                  .params = {ParamSpec::real("radius", "Radio", 1, 0.1, 5).limits(1e-3, 1e5),
                             ParamSpec::real("thickness", "Radio del tubo", 0.3, 0.01, 2).limits(1e-4, 1e5),
                             ParamSpec::vector("center", "Centro", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::integer("segments", "Divisiones", 48, 3, 200).limits(3, 2000),
                             ParamSpec::integer("sides", "Lados del tubo", 16, 3, 64).limits(3, 1000)},
                  .cook = makeTorus});
}

}  // namespace ff::nodes
