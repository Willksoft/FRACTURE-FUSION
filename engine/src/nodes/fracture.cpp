#include "ff/voronoi.h"
#include "nodes/nodes.h"
#include "scatter.h"

namespace ff::nodes {
namespace {

Geometry fracture(CookContext& c) {
    const Geometry& g = c.input(0);
    const TriMesh mesh = triangulate(g);
    if (mesh.tris.empty()) throw CookError("Hace falta una malla con caras");
    const bool closed = isClosed(mesh.tris);
    if (!closed)
        c.warn("La malla está abierta: las piezas salen huecas. Ciérrala para que tengan interior");

    std::vector<Vec3> sites;
    if (c.hasInput(1)) {
        sites = c.input(1).positions();
    } else {
        const int count = c.getInt("pieces");
        const auto seed = uint64_t(c.getInt("seed"));
        sites = closed ? scatterInVolume(mesh, count, seed, c.stopToken()) : scatterOnSurface(mesh, count, seed);
    }
    return voronoiFracture(g, sites, {.splitIslands = c.getBool("split_islands")}, c.stopToken());
}

}  // namespace

void registerFracture(Registry& registry) {
    registry.add({.id = "voronoi_fracture", .label = "Fractura Voronoi", .category = category::destroy,
                  .description = "Rompe una malla cerrada en piezas sólidas. Cada punto de corte da una pieza; "
                                 "si no se conectan puntos, se reparten al azar por el interior.",
                  .inputs = {{"Malla"}, {"Puntos de corte", true}},
                  .params = {ParamSpec::integer("pieces", "Piezas", 30, 1, 200).limits(1, 10000)
                                 .tip("Solo se usa si no hay puntos de corte conectados."),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9),
                             ParamSpec::boolean("split_islands", "Separar trozos sueltos", true)
                                 .tip("Si un corte deja trozos que no se tocan, cada uno es una pieza.")},
                  .cook = fracture, .externalKey = {}});
}

}  // namespace ff::nodes
