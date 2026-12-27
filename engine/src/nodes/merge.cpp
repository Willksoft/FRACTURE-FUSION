#include "nodes/nodes.h"

#include <algorithm>

namespace ff::nodes {
namespace {

Geometry merge(CookContext& c) {
    Geometry result;
    if (c.inputCount() == 0) c.warn("No hay nada conectado");
    bool anyPieces = false;
    for (size_t i = 0; i < c.inputCount(); ++i)
        anyPieces = anyPieces || c.input(i).points.find<int32_t>(attr::piece);

    int32_t nextPiece = 0;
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
