#include "ff/mesh_ops.h"
#include "nodes/nodes.h"

#include <algorithm>

namespace ff::nodes {
namespace {

/// Usa las piezas de la fractura o, si no las hay, las partes sueltas de la malla.
std::vector<int32_t> pieceOfPoint(const Geometry& g, int32_t& count) {
    if (const auto* pieces = g.points.find<int32_t>(attr::piece)) {
        const auto [lo, hi] = std::minmax_element(pieces->begin(), pieces->end());
        if (lo != pieces->end() && *lo >= 0 && size_t(*hi) < g.pointCount()) {
            count = *hi + 1;
            return *pieces;
        }
    }
    Pieces parts = connectedPieces(g);
    count = parts.count;
    return std::move(parts.ofPoint);
}

Geometry explode(CookContext& c) {
    Geometry g = c.input(0);
    const double amount = c.getFloat("amount");
    if (g.pointCount() == 0) return g;
    int32_t count = 0;
    const std::vector<int32_t> piece = pieceOfPoint(g, count);
    if (count < 2) c.warn("Solo hay una pieza, así que no hay nada que separar");
    if (amount == 0) return g;

    // Centro de cada pieza según su superficie; así no depende del reparto de puntos.
    const TriMesh mesh = triangulate(g);
    std::vector<Vec3d> weighted(size_t(count), Vec3d::Zero()), average(size_t(count), Vec3d::Zero());
    std::vector<double> area(size_t(count), 0), points(size_t(count), 0);
    for (const auto& t : mesh.tris) {
        const Vec3d &p = mesh.points[size_t(t[0])], &q = mesh.points[size_t(t[1])], &r = mesh.points[size_t(t[2])];
        const double a = (q - p).cross(r - p).norm();
        const auto k = size_t(piece[size_t(t[0])]);
        weighted[k] += a * (p + q + r) / 3;
        area[k] += a;
    }
    for (size_t i = 0; i < mesh.points.size(); ++i) {
        average[size_t(piece[i])] += mesh.points[i];
        points[size_t(piece[i])] += 1;
    }
    Vec3d center = Vec3d::Zero();
    double total = 0;
    for (size_t k = 0; k < size_t(count); ++k) {
        center += weighted[k];
        total += area[k];
        average[k] = area[k] > 0 ? Vec3d(weighted[k] / area[k]) : Vec3d(average[k] / std::max(points[k], 1.0));
    }
    if (total > 0)
        center /= total;
    else
        center = g.bounds().center().cast<double>();

    auto& positions = g.editPositions();
    for (size_t i = 0; i < positions.size(); ++i)
        positions[i] = (mesh.points[i] + amount * (average[size_t(piece[i])] - center)).cast<float>();
    return g;
}

}  // namespace

void registerExplode(Registry& registry) {
    registry.add({.id = "explode", .label = "Separar piezas", .category = category::destroy,
                  .description = "Aleja cada pieza del centro para ver el interior.", .inputs = {{"Piezas"}},
                  .params = {ParamSpec::real("amount", "Distancia", 0.3, 0, 2)},
                  .cook = explode, .externalKey = {}});
}

}  // namespace ff::nodes
