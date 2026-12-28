#include "ff/mesh_ops.h"
#include "ff/nearest.h"
#include "ff/texture.h"
#include "nodes/nodes.h"

#include <manifold/manifold.h>

#include <array>
#include <limits>

namespace ff::nodes {
namespace {

using manifold::Manifold;
using manifold::MeshGL64;

/// Objeto de Manifold que recuerda de qué cara sale cada triángulo.
/// `g` puede salir con menos caras: las que se quedan en nada al soldar.
Manifold solid(Geometry& g, const char* which, uint32_t& id) {
    // Los puntos repetidos dejarían abierta una malla que por fuera está cerrada.
    TriMesh mesh = triangulate(g);
    if (!mesh.tris.empty() && !isClosed(mesh.tris)) {
        g = welded(g, 1e-6f * g.bounds().diagonal());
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

/// Dónde estaba al principio cada lugar de la superficie de un objeto.
struct Source {
    const Geometry& g;
    TextureMap map;
    TriMesh mesh = triangulate(g);
    std::vector<size_t> first;  ///< Primer triángulo de cada cara.

    explicit Source(const Geometry& from) : g(from), map(from), first(from.primCount() + 1, 0) {
        for (int32_t f : mesh.sourcePrim) ++first[size_t(f) + 1];
        for (size_t f = 0; f + 1 < first.size(); ++f) first[f + 1] += first[f];
    }
    Vec3 restAt(size_t prim, const Vec3& p) const {
        Vec3 best = p;
        float most = std::numeric_limits<float>::infinity();
        for (size_t t = first[prim]; t < first[prim + 1]; ++t) {
            const auto& tri = mesh.tris[t];
            const auto corner = [&](int k) -> const Vec3& { return g.positions()[size_t(tri[size_t(k)])]; };
            const Vec3 w = closestOnTriangle(p, corner(0), corner(1), corner(2));
            const float away = (corner(0) * w.x() + corner(1) * w.y() + corner(2) * w.z() - p).squaredNorm();
            if (!(away < most)) continue;
            most = away;
            best = map.rest(tri[0]) * w.x() + map.rest(tri[1]) * w.y() + map.rest(tri[2]) * w.z();
        }
        return best;
    }
};

Geometry combine(CookContext& c) {
    Geometry a = c.input(0), b = c.input(1);
    const std::string& op = c.getString("operation");
    if (b.primCount() == 0) return op == "intersect" ? Geometry{} : a;
    if (a.primCount() == 0) return op == "union" ? b : Geometry{};
    uint32_t idA = 0, idB = 0;
    const Manifold first = solid(a, "El primero", idA);
    c.checkCancelled();
    const Manifold second = solid(b, "El segundo", idB);
    c.checkCancelled();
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
    if (a.points.find<Vec3>(attr::rest) || b.points.find<Vec3>(attr::rest)) {
        // Cada objeto trae su imagen de otra posición: se calcula en cada esquina.
        const Source sources[] = {Source(a), Source(b)};
        std::vector<Vec2> uvs(out.vertexCount());
        for (size_t f = 0; f < out.primCount(); ++f) {
            const bool fromB = cut[f];
            const auto prim = size_t(rows[f]) - (fromB ? a.primCount() : 0);
            std::array<Vec3, 3> rests;
            for (size_t k = 0; k < 3; ++k) rests[k] = sources[fromB].restAt(prim, out.positions()[size_t(out.prim(f)[k])]);
            sources[fromB].map.piece(prim, rests, &uvs[3 * f]);
        }
        setCornerUvs(out, uvs);
    }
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
