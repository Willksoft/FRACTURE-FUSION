#include "ff/bvh.h"

#include <algorithm>
#include <numeric>

namespace ff {
namespace {

float halfArea(const Bounds& b) {
    if (!b.valid()) return 0;
    const Vec3 s = b.size();
    return s.x() * s.y() + s.y() * s.z() + s.z() * s.x();
}

}  // namespace

BoxTree::BoxTree(std::span<const Bounds> boxes) {
    const auto n = boxes.size();
    if (n == 0) return;
    std::vector<Vec3> centers(n);
    std::vector<int32_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    for (size_t i = 0; i < n; ++i) centers[i] = boxes[i].center();
    nodes_.reserve(2 * n);

    struct Task {
        size_t first, last;
        int32_t parent;  ///< Rama cuyo segundo hijo es este nodo, o -1.
        int depth;
    };
    std::vector<Task> stack{{0, n, -1, 0}};
    while (!stack.empty()) {
        const Task task = stack.back();
        stack.pop_back();
        const auto index = nodes_.size();
        if (task.parent >= 0) nodes_[size_t(task.parent)].first = int32_t(index);
        Bounds box, spread;
        for (size_t i = task.first; i < task.last; ++i) {
            const auto t = size_t(order[i]);
            box.expand(boxes[t].min);
            box.expand(boxes[t].max);
            spread.expand(centers[t]);
        }
        Node node{box.min, box.max, int32_t(task.first), int32_t(task.last - task.first)};
        const size_t count = task.last - task.first;

        // Se prueban varios cortes por eje y se elige el que ahorra más trabajo.
        constexpr int kBins = 12;
        float bestCost = halfArea(box) * float(count);
        int bestAxis = -1, bestBin = 0;
        const auto binOf = [&](size_t t, int axis) {
            const float size = spread.max[axis] - spread.min[axis];
            return std::min(int((centers[t][axis] - spread.min[axis]) / size * kBins), kBins - 1);
        };
        if (count > 2 && task.depth < 60)
            for (int axis = 0; axis < 3; ++axis) {
                if (!(spread.max[axis] > spread.min[axis])) continue;
                std::array<Bounds, kBins> bins;
                std::array<size_t, kBins> counts{};
                for (size_t i = task.first; i < task.last; ++i) {
                    const auto t = size_t(order[i]);
                    const auto b = size_t(binOf(t, axis));
                    bins[b].expand(boxes[t].min);
                    bins[b].expand(boxes[t].max);
                    ++counts[b];
                }
                std::array<float, kBins> right{};
                Bounds sweep;
                size_t total = 0;
                for (int b = kBins - 1; b > 0; --b) {
                    if (counts[size_t(b)]) {
                        sweep.expand(bins[size_t(b)].min);
                        sweep.expand(bins[size_t(b)].max);
                    }
                    total += counts[size_t(b)];
                    right[size_t(b)] = halfArea(sweep) * float(total);
                }
                sweep = {};
                total = 0;
                for (int b = 0; b + 1 < kBins; ++b) {
                    if (counts[size_t(b)]) {
                        sweep.expand(bins[size_t(b)].min);
                        sweep.expand(bins[size_t(b)].max);
                    }
                    total += counts[size_t(b)];
                    const float cost = halfArea(sweep) * float(total) + right[size_t(b) + 1] + halfArea(box);
                    if (total > 0 && total < count && cost < bestCost) {
                        bestCost = cost;
                        bestAxis = axis;
                        bestBin = b;
                    }
                }
            }
        if (bestAxis < 0 && count > 8 && task.depth < 60 && spread.diagonal() > 0) {
            spread.size().maxCoeff(&bestAxis);
            bestBin = kBins / 2 - 1;
        }
        if (bestAxis >= 0) {
            const auto middle = std::partition(order.begin() + std::ptrdiff_t(task.first), order.begin() + std::ptrdiff_t(task.last),
                                               [&](int32_t t) { return binOf(size_t(t), bestAxis) <= bestBin; });
            const auto split = size_t(middle - order.begin());
            if (split > task.first && split < task.last) {
                node.count = 0;
                stack.push_back({split, task.last, int32_t(index), task.depth + 1});
                stack.push_back({task.first, split, -1, task.depth + 1});
            }
        }
        nodes_.push_back(node);
    }
    order_ = std::move(order);
}

Bvh::Bvh(const std::vector<Vec3>& points, const std::vector<std::array<int, 3>>& triangles) {
    std::vector<Bounds> boxes(triangles.size());
    for (size_t i = 0; i < boxes.size(); ++i)
        for (int v : triangles[i]) boxes[i].expand(points[size_t(v)]);
    tree_ = BoxTree(boxes);
    tris_.reserve(triangles.size());
    for (int32_t id : tree_.order()) {
        const auto& t = triangles[size_t(id)];
        const Vec3& a = points[size_t(t[0])];
        tris_.push_back({a, points[size_t(t[1])] - a, points[size_t(t[2])] - a, id});
    }
}

template <bool kAny>
RayHit Bvh::trace(const Ray& ray) const {
    RayHit hit;
    float maxT = ray.maxT;
    tree_.visit(ray, maxT, [&](int32_t first, int32_t last, float& limit) {
        for (int32_t i = first; i < last; ++i) {
            const Tri& tri = tris_[size_t(i)];
            const Vec3 p = ray.direction.cross(tri.ac);
            const float det = tri.ab.dot(p);
            if (det == 0) continue;
            const float inv = 1 / det;
            const Vec3 s = ray.origin - tri.a;
            const float u = s.dot(p) * inv;
            if (!(u >= 0 && u <= 1)) continue;
            const Vec3 q = s.cross(tri.ab);
            const float v = ray.direction.dot(q) * inv;
            if (!(v >= 0 && u + v <= 1)) continue;
            const float t = tri.ac.dot(q) * inv;
            if (t > 0 && t < limit) {
                hit = {t, tri.id, u, v};
                limit = t;
                if constexpr (kAny) return true;
            }
        }
        return false;
    });
    return hit;
}

RayHit Bvh::closest(const Ray& ray) const { return trace<false>(ray); }
bool Bvh::blocked(const Ray& ray) const { return bool(trace<true>(ray)); }

}  // namespace ff
