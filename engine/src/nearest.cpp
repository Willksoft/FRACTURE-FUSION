#include "ff/nearest.h"

#include "ff/mesh_ops.h"

#include <algorithm>

namespace ff {

Vec3 closestOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    // Ericson, «Real-Time Collision Detection», 5.1.5.
    const auto ratio = [](float x, float y) { return x + y != 0 ? x / (x + y) : 0.f; };
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = ab.dot(ap), d2 = ac.dot(ap);
    if (d1 <= 0 && d2 <= 0) return {1, 0, 0};
    const Vec3 bp = p - b;
    const float d3 = ab.dot(bp), d4 = ac.dot(bp);
    if (d3 >= 0 && d4 <= d3) return {0, 1, 0};
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        const float v = ratio(d1, -d3);
        return {1 - v, v, 0};
    }
    const Vec3 cp = p - c;
    const float d5 = ab.dot(cp), d6 = ac.dot(cp);
    if (d6 >= 0 && d5 <= d6) return {0, 0, 1};
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        const float w = ratio(d2, -d6);
        return {1 - w, 0, w};
    }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
        const float w = ratio(d4 - d3, d5 - d6);
        return {0, 1 - w, w};
    }
    const float total = va + vb + vc;
    if (!(total > 0)) return {1, 0, 0};
    return {va / total, vb / total, vc / total};
}

Nearest::Nearest(const Geometry& g) {
    std::vector<Bounds> boxes(g.pointCount());
    for (size_t i = 0; i < boxes.size(); ++i) boxes[i].expand(g.positions()[i]);
    points_ = g.positions();
    pointTree_ = BoxTree(boxes);
    const TriMesh mesh = triangulate(g);
    boxes.assign(mesh.tris.size(), {});
    for (size_t i = 0; i < mesh.tris.size(); ++i) {
        tris_.push_back({mesh.tris[i][0], mesh.tris[i][1], mesh.tris[i][2]});
        for (int32_t v : tris_.back()) boxes[i].expand(points_[size_t(v)]);
    }
    sourcePrim_ = mesh.sourcePrim;
    triTree_ = BoxTree(boxes);
}

int32_t Nearest::point(const Vec3& p, float radius) const {
    int32_t best = -1;
    float d2 = radius * radius;
    pointTree_.visitNear(p, d2, [&](int32_t first, int32_t last, float& most) {
        for (int32_t k = first; k < last; ++k) {
            const int32_t i = pointTree_.order()[size_t(k)];
            const float d = (points_[size_t(i)] - p).squaredNorm();
            if (d < most || (d == most && (best < 0 || i < best))) most = d, best = i;
        }
    });
    return best;
}

std::vector<int32_t> Nearest::pointsWithin(const Vec3& p, float radius) const {
    std::vector<int32_t> found;
    float d2 = radius * radius;
    pointTree_.visitNear(p, d2, [&](int32_t first, int32_t last, float& most) {
        for (int32_t k = first; k < last; ++k) {
            const int32_t i = pointTree_.order()[size_t(k)];
            if ((points_[size_t(i)] - p).squaredNorm() <= most) found.push_back(i);
        }
    });
    std::sort(found.begin(), found.end());
    return found;
}

Nearest::Surface Nearest::surface(const Vec3& p) const {
    Surface best;
    float d2 = std::numeric_limits<float>::infinity();
    triTree_.visitNear(p, d2, [&](int32_t first, int32_t last, float& most) {
        for (int32_t k = first; k < last; ++k) {
            const auto i = size_t(triTree_.order()[size_t(k)]);
            const auto& t = tris_[i];
            const Vec3 &a = points_[size_t(t[0])], &b = points_[size_t(t[1])], &c = points_[size_t(t[2])];
            const Vec3 w = closestOnTriangle(p, a, b, c), at = a * w.x() + b * w.y() + c * w.z();
            const float d = (at - p).squaredNorm();
            if (d < most) most = d, best = {at, sourcePrim_[i], t, w};
        }
    });
    return best;
}

}  // namespace ff
