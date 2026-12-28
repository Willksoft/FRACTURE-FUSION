#include "physics/bonds.h"

#include <algorithm>
#include <map>

namespace ff {
namespace {

struct Face {
    std::vector<Vec3d> points;
    Vec3d normal, center;
    Bounds bounds;
};

/// Área que comparten dos polígonos convexos del mismo plano.
double overlapArea(const Face& a, const Face& b) {
    std::vector<Vec3d> shape = a.points, next;
    for (size_t i = 0; i < b.points.size() && shape.size() >= 3; ++i) {
        const Vec3d &p = b.points[i], &q = b.points[(i + 1) % b.points.size()];
        const Vec3d inward = b.normal.cross(q - p);
        next.clear();
        for (size_t k = 0; k < shape.size(); ++k) {
            const Vec3d &u = shape[k], &v = shape[(k + 1) % shape.size()];
            const double du = inward.dot(u - p), dv = inward.dot(v - p);
            if (du >= 0) next.push_back(u);
            if ((du >= 0) != (dv >= 0)) next.push_back(u + (v - u) * (du / (du - dv)));
        }
        shape.swap(next);
    }
    Vec3d sum = Vec3d::Zero();
    for (size_t k = 2; k < shape.size(); ++k) sum += (shape[k - 1] - shape[0]).cross(shape[k] - shape[0]);
    return sum.norm() / 2;
}

bool touch(const Bounds& a, const Bounds& b, float margin) {
    return ((a.min.array() - margin) <= b.max.array()).all() && ((b.min.array() - margin) <= a.max.array()).all();
}

}  // namespace

std::vector<Bond> findBonds(const Geometry& g, const std::vector<int32_t>& pieceOfPoint, int32_t pieces) {
    const auto* inside = g.prims.find<int32_t>(attr::inside);
    if (!inside) return {};
    std::vector<std::vector<Face>> faces(static_cast<size_t>(pieces));
    std::vector<Bounds> bounds(size_t(pieces), Bounds{});
    for (size_t i = 0; i < g.primCount(); ++i) {
        const auto prim = g.prim(i);
        if (!(*inside)[i] || prim.size() < 3) continue;
        Face f;
        Vec3d n = Vec3d::Zero();
        f.center = Vec3d::Zero();
        for (int32_t v : prim) {
            f.points.push_back(g.positions()[size_t(v)].cast<double>());
            f.center += f.points.back() / double(prim.size());
            f.bounds.expand(g.positions()[size_t(v)]);
        }
        for (size_t k = 2; k < f.points.size(); ++k)
            n += (f.points[k - 1] - f.points[0]).cross(f.points[k] - f.points[0]);
        if (n.norm() <= 0) continue;
        f.normal = n.normalized();
        const auto piece = size_t(pieceOfPoint[size_t(prim[0])]);
        bounds[piece].expand(f.bounds.min);
        bounds[piece].expand(f.bounds.max);
        faces[piece].push_back(std::move(f));
    }

    const float margin = std::max(g.bounds().diagonal() * 1e-5f, 1e-7f);
    std::vector<int32_t> order;
    for (int32_t i = 0; i < pieces; ++i)
        if (!faces[size_t(i)].empty()) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int32_t a, int32_t b) {
        const float x = bounds[size_t(a)].min.x(), y = bounds[size_t(b)].min.x();
        return x != y ? x < y : a < b;
    });
    std::map<std::pair<int32_t, int32_t>, double> areas;
    for (size_t i = 0; i < order.size(); ++i)
        for (size_t j = i + 1; j < order.size(); ++j) {
            const auto p = size_t(order[i]), q = size_t(order[j]);
            if (bounds[q].min.x() - margin > bounds[p].max.x()) break;
            if (!touch(bounds[p], bounds[q], margin)) continue;
            double area = 0;
            for (const Face& a : faces[p])
                for (const Face& b : faces[q])
                    if (a.normal.dot(b.normal) < -0.9999 && std::abs(a.normal.dot(b.center - a.center)) < 10 * margin &&
                        touch(a.bounds, b.bounds, margin))
                        area += overlapArea(a, b);
            if (area > double(margin) * double(margin)) areas[std::minmax(int32_t(p), int32_t(q))] += area;
        }
    std::vector<Bond> bonds;
    for (const auto& [pair, area] : areas) bonds.push_back({pair.first, pair.second, area});
    return bonds;
}

}  // namespace ff
