#include "scatter.h"

#include "nodes/nodes.h"

namespace ff::nodes {
namespace {

Geometry scatter(CookContext& c) {
    const TriMesh mesh = triangulate(c.input(0));
    if (mesh.tris.empty()) throw CookError("Hace falta una malla con caras");
    const int count = c.getInt("count");
    const auto seed = uint64_t(c.getInt("seed"));
    return Geometry::fromPoints(c.getString("mode") == "surface"
                                    ? scatterOnSurface(mesh, count, seed)
                                    : scatterInVolume(mesh, count, seed, c.stopToken()));
}

}  // namespace

void registerScatter(Registry& registry) {
    registry.add({.id = "scatter", .label = "Dispersar puntos", .category = category::create,
                  .description = "Reparte puntos al azar dentro de una malla o sobre ella. "
                                 "Sirven para decidir dónde se concentra la fractura.",
                  .inputs = {{"Malla"}},
                  .params = {ParamSpec::integer("count", "Cantidad", 50, 1, 1000).limits(1, 1000000),
                             ParamSpec::choice("mode", "Dónde", {{"volume", "Dentro"}, {"surface", "En la superficie"}}),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9)},
                  .cook = scatter, .externalKey = {}});
}

}  // namespace ff::nodes
