#include "nodes/nodes.h"

#include <algorithm>

namespace ff::nodes {
namespace {

/// Primer número libre tras los de `name`.
int32_t nextNumber(const Geometry& g, std::string_view name, int32_t least) {
    const auto* all = g.points.find<int32_t>(name);
    return all && !all->empty() ? std::max(least, *std::max_element(all->begin(), all->end()) + 1) : least;
}

Geometry merge(CookContext& c) {
    Geometry result;
    if (c.inputCount() == 0) c.warn("No hay nada conectado");
    bool anyPieces = false, anyCurves = false;
    for (size_t i = 0; i < c.inputCount(); ++i) {
        anyPieces = anyPieces || c.input(i).points.find<int32_t>(attr::piece);
        anyCurves = anyCurves || c.input(i).points.find<int32_t>(attr::curve);
    }

    int32_t nextPiece = 0, nextCurve = 0;
    for (size_t i = 0; i < c.inputCount(); ++i) {
        c.checkCancelled();
        Geometry part = c.input(i);
        if (anyPieces && part.pointCount() > 0) {
            // Los números de pieza se desplazan para que dos objetos no compartan
            // ninguno. Lo que no está fracturado pasa a ser una pieza entera.
            auto& points = part.points.edit<int32_t>(attr::piece);
            for (int32_t& p : points) p += nextPiece;
            for (int32_t& p : part.prims.edit<int32_t>(attr::piece)) p += nextPiece;
            nextPiece = *std::max_element(points.begin(), points.end()) + 1;
        }
        if (anyCurves && part.pointCount() > 0) {
            // Lo que no es una curva se marca con -1, para que no se tome por una.
            const bool isCurve = part.points.find<int32_t>(attr::curve);
            for (int32_t& id : part.points.edit<int32_t>(attr::curve)) id = !isCurve || id < 0 ? -1 : id + nextCurve;
            nextCurve = nextNumber(part, attr::curve, nextCurve);
        }
        result.append(part);
    }
    return result;
}

}  // namespace

void registerMerge(Registry& registry) {
    registry.add({.id = "merge", .label = "Unir", .category = category::organize,
                  .description = "Junta varios objetos en uno. Admite cualquier número de entradas.",
                  .inputs = {}, .variadic = true, .params = {}, .cook = merge, .externalKey = {}});
}

}  // namespace ff::nodes
