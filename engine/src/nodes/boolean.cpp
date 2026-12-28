#include "ff/mesh_ops.h"
#include "nodes/nodes.h"

#include <manifold/manifold.h>

namespace ff::nodes {
namespace {

using manifold::Manifold;
using manifold::MeshGL64;

/// Objeto de Manifold que recuerda de qué cara sale cada triángulo.
Manifold solid(const Geometry& input, const char* which, uint32_t& id) {
    // Los puntos repetidos dejarían abierta una malla que por fuera está cerrada.
    Geometry g = input;
    TriMesh mesh = triangulate(g);
    if (!mesh.tris.empty() && !isClosed(mesh.tris)) {
        g = welded(input, 1e-6f * input.bounds().diagonal());
        mesh = triangulate(g);
    }
    if (mesh.tris.empty() || !isClosed(mesh.tris))
        throw CookError(std::string(which) + " no es un objeto cerrado. Prueba antes con Soldar puntos o Remallar");
    MeshGL64 m;
    for (const Vec3d& p : mesh.points) m.vertProperties.insert(m.vertProperties.end(), {p.x(), p.y(), p.z()});
    for (size_t t = 0; t < mesh.tris.size(); ++t) {
        for (int v : mesh.tris[t]) m.triVerts.push_back(uint64_t(v));
        m.faceID.push_back(uint64_t(mesh.sourcePrim[t]));
    }
    id = Manifold::ReserveIDs(1);
    m.runOriginalID = {id};
    m.runIndex = {0, m.triVerts.size()};
    Manifold out(m);
    if (out.Status() != Manifold::Error::NoError)
        throw CookError(std::string(which) + " tiene caras mal unidas. Prueba antes con Remallar");
    return out;
}

Geometry combine(CookContext& c) {
    const Geometry &a = c.input(0), &b = c.input(1);
    if (b.primCount() == 0) return a;
    uint32_t idA = 0, idB = 0;
    const Manifold first = solid(a, "El primero", idA);
    c.checkCancelled();
    const Manifold second = solid(b, "El segundo", idB);
    c.checkCancelled();
    const std::string& op = c.getString("operation");
    const Manifold result = first.Boolean(second, op == "union"      ? manifold::OpType::Add
                                                  : op == "subtract" ? manifold::OpType::Subtract
                                                                     : manifold::OpType::Intersect);
    if (result.Status() != Manifold::Error::NoError) throw CookError("No se han podido combinar los objetos");
    const MeshGL64 m = result.GetMeshGL64();

    std::vector<int32_t> target(m.NumVert());
    for (size_t i = 0; i < target.size(); ++i) target[i] = int32_t(i);
    for (size_t i = 0; i < m.mergeFromVert.size(); ++i) target[m.mergeFromVert[i]] = int32_t(m.mergeToVert[i]);
    std::vector<int32_t> index(target.size(), -1);
    std::vector<Vec3> points;
    for (size_t i = 0; i < target.size(); ++i)
        if (target[i] == int32_t(i)) {
            const double* p = &m.vertProperties[i * m.numProp];
            index[i] = int32_t(points.size());
            points.push_back(Vec3(float(p[0]), float(p[1]), float(p[2])));
        }
    std::vector<int32_t> starts{0}, vertices, rows;
    std::vector<uint8_t> cut;
    for (size_t run = 0; run + 1 < m.runIndex.size(); ++run) {
        const bool fromB = m.runOriginalID[run] == idB;
        for (size_t t = m.runIndex[run] / 3; t < m.runIndex[run + 1] / 3; ++t) {
            for (size_t k = 0; k < 3; ++k) vertices.push_back(index[size_t(target[m.triVerts[3 * t + k]])]);
            starts.push_back(int32_t(vertices.size()));
            rows.push_back(int32_t(m.faceID[t]) + (fromB ? int32_t(a.primCount()) : 0));
            cut.push_back(fromB);
        }
    }
    Geometry out = Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
    AttributeTable both = a.prims;
    both.append(b.prims);
    out.prims = both.gather(rows);
    out.prims.remove(attr::piece);
    if (op == "subtract" && c.getBool("mark_cuts")) {
        auto& inside = out.prims.edit<int32_t>(attr::inside);
        for (size_t i = 0; i < cut.size(); ++i)
            if (cut[i]) inside[i] = 1;
    }
    out.detail = a.detail;
    out.volumes = a.volumes;
    return out;
}

}  // namespace

void registerBoolean(Registry& registry) {
    registry.add({.id = "boolean", .label = "Combinar formas", .category = category::modify,
                  .description = "Une dos objetos cerrados, resta el segundo al primero o deja solo lo común (booleana).",
                  .inputs = {{"Objeto"}, {"Con"}},
                  .params = {ParamSpec::choice("operation", "Operación", {{"subtract", "Restar"}, {"union", "Unir"}, {"intersect", "Lo común"}}),
                             ParamSpec::boolean("mark_cuts", "Marcar lo cortado como interior", true)
                                 .tip("Así se le puede dar otro material con «Los cortes».")},
                  .cook = combine});
}

}  // namespace ff::nodes
