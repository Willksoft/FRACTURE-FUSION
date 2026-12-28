#include "expression.h"
#include "ff/mesh_ops.h"
#include "nodes/nodes.h"

#include <Eigen/LU>

#include <algorithm>
#include <map>
#include <queue>
#include <set>
#include <tuple>
#include <utility>

namespace ff::nodes {
namespace {

/// Error de un punto respecto a un conjunto de planos (Garland y Heckbert).
struct Quadric {
    Eigen::Matrix3d a = Eigen::Matrix3d::Zero();
    Vec3d b = Vec3d::Zero();
    double c = 0;
    static Quadric plane(const Vec3d& n, double d, double weight) { return {weight * n * n.transpose(), weight * d * n, weight * d * d}; }
    void add(const Quadric& o) { a += o.a, b += o.b, c += o.c; }
    double at(const Vec3d& p) const { return std::max(0.0, p.dot(a * p) + 2 * b.dot(p) + c); }
};

class Reducer {
public:
    Reducer(const Geometry& g, TriMesh mesh) : points_(std::move(mesh.points)), tris_(std::move(mesh.tris)) {
        faces_.resize(points_.size());
        quadrics_.resize(points_.size());
        version_.assign(points_.size(), 0);
        border_.assign(points_.size(), 0);
        alive_.assign(tris_.size(), 1);
        blocked_.resize(points_.size());
        count_ = tris_.size();
        const auto* material = g.prims.find<int32_t>("material");
        const auto* inside = g.prims.find<int32_t>(attr::inside);
        const auto kind = [&](int t) {
            const auto f = size_t(mesh.sourcePrim[size_t(t)]);
            return std::pair(material ? (*material)[f] : 0, inside ? (*inside)[f] : 0);
        };
        std::map<std::pair<int, int>, std::vector<int>> edges;
        for (size_t t = 0; t < tris_.size(); ++t) {
            const Vec3d n = cross(tris_[t]);
            const double area = n.norm();
            for (size_t k = 0; k < 3; ++k) {
                const int a = tris_[t][k], b = tris_[t][(k + 1) % 3];
                faces_[size_t(a)].push_back(int(t));
                edges[std::minmax(a, b)].push_back(int(t));
                if (area > 0) quadrics_[size_t(a)].add(Quadric::plane(n / area, -n.dot(points_[size_t(a)]) / area, area));
            }
        }
        for (const auto& [edge, around] : edges) {
            if (around.size() == 2 && kind(around[0]) == kind(around[1])) continue;
            const bool open = around.size() != 2;
            const Vec3d &p = points_[size_t(edge.first)], &q = points_[size_t(edge.second)];
            // Un plano vertical en cada borde impide que se mueva.
            for (int t : around) {
                const Vec3d n = cross(tris_[size_t(t)]).cross(q - p);
                if (!(n.norm() > 0)) continue;
                const Quadric wall = Quadric::plane(n.normalized(), -n.normalized().dot(p), 100 * (q - p).squaredNorm());
                quadrics_[size_t(edge.first)].add(wall);
                quadrics_[size_t(edge.second)].add(wall);
            }
            if (open) border_[size_t(edge.first)] = border_[size_t(edge.second)] = 1;
        }
        for (const auto& [edge, around] : edges) propose(edge.first, edge.second);
    }

    void run(CookContext& c, size_t target) {
        size_t steps = 0;
        while (count_ > target && !queue_.empty()) {
            if (++steps % 1024 == 0) c.checkCancelled();
            Move m = queue_.top();
            queue_.pop();
            if (m.stamp != version_[size_t(m.a)] + version_[size_t(m.b)] || faces_[size_t(m.a)].empty() || faces_[size_t(m.b)].empty()) continue;
            if (place(m)) {
                collapse(m);
            } else {
                blocked_[size_t(m.a)].insert(m.b);
                blocked_[size_t(m.b)].insert(m.a);
            }
        }
    }

    Geometry result(const Geometry& g, const std::vector<int32_t>& sourcePrim) const {
        std::vector<int32_t> starts{0}, vertices, rows;
        for (size_t t = 0; t < tris_.size(); ++t) {
            if (!alive_[t]) continue;
            vertices.insert(vertices.end(), tris_[t].begin(), tris_[t].end());
            starts.push_back(int32_t(vertices.size()));
            rows.push_back(sourcePrim[t]);
        }
        Geometry out = g;
        auto& positions = out.editPositions();
        for (size_t i = 0; i < positions.size(); ++i) positions[i] = points_[i].cast<float>();
        out.setTopology(std::move(starts), std::move(vertices));
        out.prims = g.prims.gather(rows);
        std::vector<uint8_t> unused(positions.size(), 0);
        for (int32_t v : g.vertices()) unused[size_t(v)] = faces_[size_t(v)].empty();
        return withoutPoints(out, unused);
    }

private:
    struct Move {
        double cost;
        int a, b;
        uint32_t stamp;
        Vec3d to;
        // Los empates se resuelven por número, para repetir siempre el resultado.
        bool operator<(const Move& o) const { return std::tie(cost, a, b) > std::tie(o.cost, o.a, o.b); }
    };

    Vec3d cross(const Triangle& t) const {
        const Vec3d& a = points_[size_t(t[0])];
        return (points_[size_t(t[1])] - a).cross(points_[size_t(t[2])] - a);
    }

    void propose(int a, int b) {
        if (a > b) std::swap(a, b);
        Quadric q = quadrics_[size_t(a)];
        q.add(quadrics_[size_t(b)]);
        const Vec3d &p = points_[size_t(a)], &r = points_[size_t(b)], middle = (p + r) / 2;
        Vec3d best = middle;
        for (const Vec3d& x : {p, r})
            if (q.at(x) < q.at(best)) best = x;
        // El lugar óptimo solo sirve si está bien definido y cerca.
        const double scale = q.a.trace() / 3;
        if (scale > 0 && std::abs(q.a.determinant()) > 1e-4 * scale * scale * scale) {
            const Vec3d x = -q.a.inverse() * q.b;
            if ((x - middle).norm() < 2 * (r - p).norm() && q.at(x) < q.at(best)) best = x;
        }
        // En lo plano todo cuesta cero: se quitan antes las aristas cortas.
        const double cost = q.at(best) + 1e-6 * (r - p).squaredNorm() * (r - p).squaredNorm();
        queue_.push({cost, a, b, version_[size_t(a)] + version_[size_t(b)], best});
    }

    static bool has(const Triangle& t, int v) { return t[0] == v || t[1] == v || t[2] == v; }
    std::vector<int> neighbours(int v) const {
        std::vector<int> n;
        for (int t : faces_[size_t(v)])
            for (int w : tris_[size_t(t)])
                if (w != v) n.push_back(w);
        std::sort(n.begin(), n.end());
        n.erase(std::unique(n.begin(), n.end()), n.end());
        return n;
    }

    /// Busca un lugar igual de bueno en el que la unión no rompa nada. En lo plano
    /// sirven varios, y a veces solo uno de los extremos no da la vuelta a una cara.
    bool place(Move& m) const {
        if (allowed(m)) return true;
        Quadric q = quadrics_[size_t(m.a)];
        q.add(quadrics_[size_t(m.b)]);
        const Vec3d &p = points_[size_t(m.a)], &r = points_[size_t(m.b)];
        for (const Vec3d& x : {p, r, Vec3d((p + r) / 2)}) {
            if (q.at(x) > m.cost) continue;
            m.to = x;
            if (allowed(m)) return true;
        }
        return false;
    }

    /// Cierto si juntar los dos puntos no rompe la malla ni da la vuelta a una cara.
    bool allowed(const Move& m) const {
        const auto na = neighbours(m.a), nb = neighbours(m.b);
        std::vector<int> common;
        std::set_intersection(na.begin(), na.end(), nb.begin(), nb.end(), std::back_inserter(common));
        size_t shared = 0;
        for (int t : faces_[size_t(m.a)]) shared += has(tris_[size_t(t)], m.b);
        if (shared == 0 || common.size() != shared) return false;
        if (shared > 1 && border_[size_t(m.a)] && border_[size_t(m.b)]) return false;
        int twins = 0;
        for (const auto& [v, other] : {std::pair(m.a, m.b), {m.b, m.a}})
            for (int t : faces_[size_t(v)]) {
                Triangle moved = tris_[size_t(t)];
                if (has(moved, other)) continue;
                const Vec3d before = cross(moved);
                Vec3d p[3];
                bool twin = true;  // sus otros dos puntos son comunes
                for (size_t k = 0; k < 3; ++k) {
                    p[k] = moved[k] == v ? m.to : points_[size_t(moved[k])];
                    if (moved[k] != v) twin = twin && std::binary_search(common.begin(), common.end(), moved[k]);
                }
                // Si los dos lados tienen una así, quedarían pegadas una a otra.
                if (twin && v == m.b && twins > 0) return false;
                twins += twin;
                const Vec3d after = (p[1] - p[0]).cross(p[2] - p[0]);
                if (before.dot(after) < 0.2 * before.norm() * after.norm() || !(after.norm() > 1e-6 * before.norm())) return false;
            }
        return true;
    }

    void collapse(const Move& m) {
        const auto a = size_t(m.a), b = size_t(m.b);
        points_[a] = m.to;
        quadrics_[a].add(quadrics_[b]);
        border_[a] = border_[a] || border_[b];
        for (int t : faces_[b]) {
            Triangle& tri = tris_[size_t(t)];
            if (has(tri, m.a)) {
                alive_[size_t(t)] = 0;
                --count_;
                for (int v : tri)
                    if (v != m.b) std::erase(faces_[size_t(v)], t);
                continue;
            }
            for (int& v : tri)
                if (v == m.b) v = m.a;
            faces_[a].push_back(t);
        }
        faces_[b].clear();
        for (int w : std::exchange(blocked_[a], {})) blocked_[size_t(w)].erase(m.a);
        for (int w : std::exchange(blocked_[b], {})) blocked_[size_t(w)].erase(m.b);
        ++version_[a];
        const auto around = neighbours(m.a);
        for (int v : around) propose(m.a, v);
        // Lo que antes no se podía hacer cerca de aquí, quizá ahora sí.
        for (int v : around)
            for (int w : std::exchange(blocked_[size_t(v)], {})) {
                blocked_[size_t(w)].erase(v);
                const auto beside = neighbours(v);
                if (w != m.a && std::binary_search(beside.begin(), beside.end(), w)) propose(v, w);
            }
    }

    std::vector<Vec3d> points_;
    std::vector<Triangle> tris_;
    std::vector<std::vector<int>> faces_;
    std::vector<Quadric> quadrics_;
    std::vector<std::set<int>> blocked_;  ///< Uniones que hoy romperían la malla.
    std::vector<uint32_t> version_;
    std::vector<uint8_t> border_, alive_;
    std::priority_queue<Move> queue_;
    size_t count_ = 0;
};

}  // namespace

void registerReduce(Registry& registry) {
    registry.add({.id = "reduce", .label = "Reducir", .category = category::modify,
                  .description = "Quita caras donde menos se nota. Aligera mallas pesadas para que todo vaya más rápido.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::real("keep", "Parte que se conserva", 0.3, 0.01, 1).limits(0, 1)},
                  .cook = [](CookContext& c) {
                      const Geometry& g = c.input(0);
                      if (g.primCount() == 0 || c.getFloat("keep") >= 1) return g;
                      TriMesh mesh = triangulate(g);
                      const auto source = mesh.sourcePrim;
                      const auto target = size_t(double(mesh.tris.size()) * c.getFloat("keep"));
                      Reducer reducer(g, std::move(mesh));
                      reducer.run(c, target);
                      return reducer.result(g, source);
                  }});
}

}  // namespace ff::nodes
