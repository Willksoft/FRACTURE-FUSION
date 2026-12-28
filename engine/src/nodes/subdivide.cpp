#include "ff/mesh_ops.h"
#include "nodes/nodes.h"

#include <algorithm>
#include <unordered_map>

namespace ff::nodes {
namespace {

constexpr size_t kMaxFaces = 8'000'000;

/// Un paso de Catmull-Clark: cada cara de n lados pasa a ser n cuadrados.
Geometry subdivided(CookContext& c, const Geometry& g, bool smooth) {
    struct Edge {
        int32_t a, b;
        int32_t faces[2] = {-1, -1};
        int count = 0;
    };
    const size_t np = g.pointCount(), nf = g.primCount();
    std::vector<Edge> edges;
    std::vector<int32_t> edgeOf(g.vertexCount());  // arista que sale de cada esquina
    std::unordered_map<uint64_t, int32_t> known;
    known.reserve(g.vertexCount());
    for (size_t f = 0; f < nf; ++f) {
        const auto p = g.prim(f);
        for (size_t k = 0; k < p.size(); ++k) {
            const int32_t a = p[k], b = p[(k + 1) % p.size()], lo = std::min(a, b), hi = std::max(a, b);
            const auto [it, isNew] = known.try_emplace(uint64_t(lo) << 32 | uint32_t(hi), int32_t(edges.size()));
            if (isNew) edges.push_back({lo, hi});
            Edge& e = edges[size_t(it->second)];
            if (e.count < 2) e.faces[e.count] = int32_t(f);
            ++e.count;
            edgeOf[size_t(g.primStarts()[f]) + k] = it->second;
        }
    }
    c.checkCancelled();

    // Vecinos de cada punto. Los del borde solo atienden a las aristas del borde.
    std::vector<std::vector<int32_t>> pointEdges(np), pointFaces(np);
    std::vector<int> borders(np, 0);
    for (size_t e = 0; e < edges.size(); ++e)
        for (int32_t v : {edges[e].a, edges[e].b}) {
            pointEdges[size_t(v)].push_back(int32_t(e));
            borders[size_t(v)] += edges[e].count != 2;
        }
    for (size_t f = 0; f < nf; ++f)
        for (int32_t v : g.prim(f)) pointFaces[size_t(v)].push_back(int32_t(f));

    RowMix mix;
    const auto addFace = [&](int32_t f, float weight) {
        const auto p = g.prim(size_t(f));
        for (int32_t v : p) mix.add(v, weight / float(p.size()));
    };
    for (size_t v = 0; v < np; ++v) {
        const auto n = float(pointEdges[v].size());
        const auto self = int32_t(v);
        if (!smooth || pointFaces[v].empty() || (borders[v] != 0 && borders[v] != 2)) {
            mix.add(self, 1);
        } else if (borders[v] == 2) {
            // Una esquina suelta de una sola cara se queda en su sitio.
            if (pointFaces[v].size() == 1) {
                mix.add(self, 1);
            } else {
                mix.add(self, 0.75f);
                for (int32_t e : pointEdges[v])
                    if (edges[size_t(e)].count != 2) mix.add(edges[size_t(e)].a == self ? edges[size_t(e)].b : edges[size_t(e)].a, 0.125f);
            }
        } else {
            // (F + 2R + (n-3)P) / n, con R la media de los centros de las aristas.
            mix.add(self, (n - 3) / n + 1 / n);
            for (int32_t e : pointEdges[v]) mix.add(edges[size_t(e)].a == self ? edges[size_t(e)].b : edges[size_t(e)].a, 1 / (n * n));
            for (int32_t f : pointFaces[v]) addFace(f, 1 / (n * float(pointFaces[v].size())));
        }
        mix.close();
    }
    for (const Edge& e : edges) {
        const bool inner = smooth && e.count == 2;
        mix.add(e.a, inner ? 0.25f : 0.5f);
        mix.add(e.b, inner ? 0.25f : 0.5f);
        if (inner)
            for (int32_t f : e.faces) addFace(f, 0.25f);
        mix.close();
    }
    for (size_t f = 0; f < nf; ++f) {
        if (g.prim(f).empty()) mix.add(0, 0);
        addFace(int32_t(f), 1);
        mix.close();
    }

    std::vector<int32_t> starts{0}, vertices, rows;
    vertices.reserve(4 * g.vertexCount());
    for (size_t f = 0; f < nf; ++f) {
        const auto p = g.prim(f);
        const auto first = size_t(g.primStarts()[f]);
        for (size_t k = 0; k < p.size(); ++k) {
            const auto edge = [&](size_t i) { return int32_t(np) + edgeOf[first + i % p.size()]; };
            vertices.insert(vertices.end(), {p[k], edge(k), int32_t(np + edges.size() + f), edge(k + p.size() - 1)});
            starts.push_back(int32_t(vertices.size()));
            rows.push_back(int32_t(f));
        }
    }
    Geometry out;
    out.points = mixed(g.points, mix);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(rows);
    out.detail = g.detail;
    out.volumes = g.volumes;
    return out;
}

}  // namespace

void registerSubdivide(Registry& registry) {
    registry.add({.id = "subdivide", .label = "Subdividir", .category = category::modify,
                  .description = "Parte cada cara en cuatro y redondea la forma, como en el modelado de personajes.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::integer("levels", "Niveles", 2, 0, 4).limits(0, 8)
                                 .tip("Cada nivel multiplica por cuatro las caras."),
                             ParamSpec::boolean("smooth", "Redondear", true)},
                  .cook = [](CookContext& c) {
                      Geometry g = c.input(0);
                      for (int i = 0; i < c.getInt("levels"); ++i) {
                          c.checkCancelled();
                          if (g.vertexCount() > kMaxFaces) throw CookError("Saldrían demasiadas caras. Baja el número de niveles");
                          g = subdivided(c, g, c.getBool("smooth"));
                      }
                      return g;
                  }});
}

}  // namespace ff::nodes
