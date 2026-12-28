#include "ff/mesh_ops.h"

#include "ff/nearest.h"
#include "parallel.h"

#include <cmath>

#include <algorithm>
#include <numeric>

namespace ff {
namespace {

Vec3d polygonNormal(const std::vector<Vec3d>& points, std::span<const int32_t> prim) {
    Vec3d normal = Vec3d::Zero();
    const Vec3d& origin = points[size_t(prim[0])];
    for (size_t k = 1; k + 1 < prim.size(); ++k)
        normal += (points[size_t(prim[k])] - origin).cross(points[size_t(prim[k + 1])] - origin);
    return normal;
}

void addPolygon(TriMesh& mesh, std::span<const int32_t> prim, int32_t source) {
    const auto emit = [&](int a, int b, int c) {
        mesh.tris.push_back({a, b, c});
        mesh.sourcePrim.push_back(source);
    };
    if (prim.size() < 3) return;
    if (prim.size() == 3) return emit(prim[0], prim[1], prim[2]);

    const auto& p = mesh.points;
    if (prim.size() == 4) {
        // Se elige la diagonal que da los triángulos menos alargados. El signo
        // descarta la que se saldría de un cuadrilátero cóncavo.
        const Vec3d &a = p[size_t(prim[0])], &b = p[size_t(prim[1])], &c = p[size_t(prim[2])], &d = p[size_t(prim[3])];
        const Vec3d normal = (c - a).cross(d - b);
        const auto quality = [&](const Vec3d& p0, const Vec3d& p1, const Vec3d& p2, const Vec3d& p3) {
            const double diagonal = (p2 - p0).squaredNorm();
            const double worst = std::min((p1 - p0).cross(p2 - p0).dot(normal), (p2 - p0).cross(p3 - p0).dot(normal));
            return diagonal > 0 ? worst / diagonal : 0.0;
        };
        if (quality(a, b, c, d) >= quality(b, c, d, a)) {
            emit(prim[0], prim[1], prim[2]);
            emit(prim[0], prim[2], prim[3]);
        } else {
            emit(prim[0], prim[1], prim[3]);
            emit(prim[1], prim[2], prim[3]);
        }
        return;
    }
    const Vec3d normal = polygonNormal(p, prim);
    if (normal.squaredNorm() == 0) {
        for (size_t k = 1; k + 1 < prim.size(); ++k) emit(prim[0], prim[k], prim[k + 1]);
        return;
    }
    Vec3d u, v;
    planeBasis(normal.normalized(), u, v);
    std::vector<Vec2d> flat;
    for (int32_t i : prim) flat.emplace_back(p[size_t(i)].dot(u), p[size_t(i)].dot(v));
    std::vector<int> loop(prim.size());
    std::iota(loop.begin(), loop.end(), 0);
    for (const auto& t : triangulateLoops(flat, {loop}))
        emit(prim[size_t(t[0])], prim[size_t(t[1])], prim[size_t(t[2])]);
}

}  // namespace

TriMesh triangulate(const Geometry& geometry) {
    TriMesh mesh;
    mesh.points.reserve(geometry.pointCount());
    for (const Vec3& p : geometry.positions()) mesh.points.push_back(p.cast<double>());
    mesh.tris.reserve(geometry.primCount() * 2);
    mesh.sourcePrim.reserve(geometry.primCount() * 2);
    for (size_t i = 0; i < geometry.primCount(); ++i) addPolygon(mesh, geometry.prim(i), int32_t(i));
    return mesh;
}

bool isClosed(std::span<const Triangle> tris) {
    if (tris.empty()) return false;
    struct Edge {
        int a, b, direction;
        bool operator<(const Edge& o) const { return a != o.a ? a < o.a : b < o.b; }
    };
    std::vector<Edge> edges;
    edges.reserve(tris.size() * 3);
    for (const auto& t : tris)
        for (size_t k = 0; k < 3; ++k) {
            const int a = t[k], b = t[(k + 1) % 3];
            if (a != b) edges.push_back(a < b ? Edge{a, b, 1} : Edge{b, a, -1});
        }
    std::sort(edges.begin(), edges.end());
    for (size_t i = 0; i < edges.size();) {
        int balance = 0;
        size_t j = i;
        for (; j < edges.size() && edges[j].a == edges[i].a && edges[j].b == edges[i].b; ++j)
            balance += edges[j].direction;
        if (balance != 0) return false;
        i = j;
    }
    return true;
}

bool isClosed(const Geometry& geometry) { return isClosed(triangulate(geometry).tris); }

double signedVolume(std::span<const Vec3d> points, std::span<const Triangle> tris) {
    if (tris.empty()) return 0;
    // Medir desde un punto de la propia malla conserva precisión lejos del origen.
    const Vec3d origin = points[size_t(tris[0][0])];
    double sum = 0;
    for (const auto& t : tris) {
        const Vec3d a = points[size_t(t[0])] - origin, b = points[size_t(t[1])] - origin,
                    c = points[size_t(t[2])] - origin;
        sum += a.dot(b.cross(c));
    }
    return sum / 6.0;
}

double signedVolume(const Geometry& geometry) {
    const TriMesh mesh = triangulate(geometry);
    return signedVolume(mesh.points, mesh.tris);
}

std::vector<Vec3> pointNormals(const Geometry& geometry) {
    std::vector<Vec3d> points;
    points.reserve(geometry.pointCount());
    for (const Vec3& p : geometry.positions()) points.push_back(p.cast<double>());

    std::vector<Vec3d> sums(points.size(), Vec3d::Zero());
    for (size_t i = 0; i < geometry.primCount(); ++i) {
        const auto prim = geometry.prim(i);
        if (prim.size() < 3) continue;
        const Vec3d normal = polygonNormal(points, prim);
        for (int32_t v : prim) sums[size_t(v)] += normal;
    }
    std::vector<Vec3> normals;
    normals.reserve(sums.size());
    for (const Vec3d& s : sums) {
        const double length = s.norm();
        normals.push_back(length > 0 ? Vec3((s / length).cast<float>()) : Vec3(Vec3::Zero()));
    }
    return normals;
}

Pieces connectedPieces(const Geometry& geometry) {
    std::vector<int32_t> parent(geometry.pointCount());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&](int32_t i) {
        while (parent[size_t(i)] != i) i = parent[size_t(i)] = parent[size_t(parent[size_t(i)])];
        return i;
    };
    for (size_t i = 0; i < geometry.primCount(); ++i) {
        const auto prim = geometry.prim(i);
        for (size_t k = 1; k < prim.size(); ++k) {
            const int32_t a = root(prim[0]), b = root(prim[k]);
            parent[size_t(std::max(a, b))] = std::min(a, b);
        }
    }
    Pieces pieces;
    pieces.ofPoint.resize(parent.size());
    std::vector<int32_t> number(parent.size(), -1);
    for (size_t i = 0; i < parent.size(); ++i) {
        auto& n = number[size_t(root(int32_t(i)))];
        if (n < 0) n = pieces.count++;
        pieces.ofPoint[i] = n;
    }
    pieces.ofPrim.reserve(geometry.primCount());
    for (size_t i = 0; i < geometry.primCount(); ++i) {
        const auto prim = geometry.prim(i);
        pieces.ofPrim.push_back(prim.empty() ? 0 : pieces.ofPoint[size_t(prim[0])]);
    }
    return pieces;
}

std::vector<Vec3> cornerNormals(const Geometry& g, const TriMesh& mesh, float smoothAngle) {
    const auto& points = g.positions();
    const auto* insides = g.prims.find<int32_t>(attr::inside);
    const auto isInside = [&](size_t prim) { return insides && (*insides)[prim] != 0; };

    // Normal de cada cara, con longitud proporcional a su área.
    std::vector<Vec3> weighted(g.primCount()), normals(g.primCount());
    parallelFor(g.primCount(), 256, [&](size_t i) {
        const auto prim = g.prim(i);
        Vec3d n = Vec3d::Zero();
        for (size_t k = 1; k + 1 < prim.size(); ++k) {
            const Vec3d a = points[size_t(prim[0])].cast<double>();
            n += (points[size_t(prim[k])].cast<double>() - a).cross(points[size_t(prim[k + 1])].cast<double>() - a);
        }
        const double length = n.norm();
        weighted[i] = n.cast<float>();
        normals[i] = length > 0 ? Vec3((n / length).cast<float>()) : Vec3(0, 1, 0);
    });

    // Caras que tocan cada punto, en una lista compacta.
    std::vector<int32_t> firstPrim(points.size() + 1, 0), primsOf(g.vertexCount());
    for (int32_t v : g.vertices()) ++firstPrim[size_t(v) + 1];
    for (size_t i = 1; i < firstPrim.size(); ++i) firstPrim[i] += firstPrim[i - 1];
    {
        std::vector<int32_t> next(firstPrim.begin(), firstPrim.end() - 1);
        for (size_t i = 0; i < g.primCount(); ++i)
            for (int32_t v : g.prim(i)) primsOf[size_t(next[size_t(v)]++)] = int32_t(i);
    }

    const float smoothest = std::cos(smoothAngle * float(kPi) / 180);
    const auto cornerNormal = [&](size_t prim, int32_t point) {
        if (isInside(prim)) return normals[prim];  // los cortes son planos
        Vec3 sum = Vec3::Zero();
        for (int32_t k = firstPrim[size_t(point)]; k < firstPrim[size_t(point) + 1]; ++k) {
            const auto other = size_t(primsOf[size_t(k)]);
            if (!isInside(other) && normals[other].dot(normals[prim]) >= smoothest) sum += weighted[other];
        }
        const float length = sum.norm();
        return length > 0 ? Vec3(sum / length) : normals[prim];
    };

    std::vector<Vec3> corners(mesh.tris.size() * 3);
    parallelFor(mesh.tris.size(), 256, [&](size_t t) {
        for (size_t k = 0; k < 3; ++k) corners[3 * t + k] = cornerNormal(size_t(mesh.sourcePrim[t]), mesh.tris[t][k]);
    });
    return corners;
}

Geometry welded(const Geometry& g, float distance) {
    const Nearest nearest(g);
    std::vector<int32_t> target(g.pointCount(), -1), rows, index(g.pointCount(), -1);
    for (size_t i = 0; i < target.size(); ++i) {
        if (target[i] >= 0) continue;
        index[i] = int32_t(rows.size());
        rows.push_back(int32_t(i));
        target[i] = int32_t(i);
        for (int32_t j : nearest.pointsWithin(g.positions()[i], distance))
            if (target[size_t(j)] < 0) target[size_t(j)] = int32_t(i);
    }
    std::vector<int32_t> starts{0}, vertices, primRows, face;
    for (size_t i = 0; i < g.primCount(); ++i) {
        face.clear();
        for (int32_t v : g.prim(i)) {
            const int32_t w = index[size_t(target[size_t(v)])];
            if (face.empty() || face.back() != w) face.push_back(w);
        }
        while (face.size() > 1 && face.front() == face.back()) face.pop_back();
        std::vector<int32_t> distinct = face;
        std::sort(distinct.begin(), distinct.end());
        if (std::unique(distinct.begin(), distinct.end()) - distinct.begin() < 3) continue;
        vertices.insert(vertices.end(), face.begin(), face.end());
        starts.push_back(int32_t(vertices.size()));
        primRows.push_back(int32_t(i));
    }
    Geometry out;
    out.points = g.points.gather(rows);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(primRows);
    out.detail = g.detail;
    out.volumes = g.volumes;
    return out;
}

AttributeTable mixed(const AttributeTable& table, const RowMix& mix) {
    std::vector<int32_t> firsts(mix.size(), -1);
    for (size_t i = 0; i < firsts.size(); ++i)
        if (mix.starts[i] < mix.starts[i + 1]) firsts[i] = mix.rows[size_t(mix.starts[i])];
    AttributeTable out = table.gather(firsts);
    const auto blend = [&]<class T>(const std::vector<T>& from, std::vector<T>& to, T zero) {
        parallelFor(to.size(), 2048, [&](size_t i) {
            T sum = zero;
            for (auto k = size_t(mix.starts[i]); k < size_t(mix.starts[i + 1]); ++k) sum += mix.weights[k] * from[size_t(mix.rows[k])];
            to[i] = sum;
        });
    };
    for (const std::string& name : table.names()) {
        if (const auto* f = table.find<float>(name)) blend(*f, out.edit<float>(name), 0.f);
        if (const auto* v = table.find<Vec3>(name)) blend(*v, out.edit<Vec3>(name), Vec3(Vec3::Zero()));
    }
    return out;
}

}  // namespace ff
