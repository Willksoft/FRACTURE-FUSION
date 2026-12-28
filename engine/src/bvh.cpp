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

Bvh::Bvh(const std::vector<Vec3>& points, const std::vector<std::array<int, 3>>& triangles) {
    const auto n = triangles.size();
    if (n == 0) return;
    std::vector<Bounds> boxes(n);
    std::vector<Vec3> centers(n);
    std::vector<int32_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    for (size_t i = 0; i < n; ++i) {
        for (int v : triangles[i]) boxes[i].expand(points[size_t(v)]);
        centers[i] = boxes[i].center();
    }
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
    tris_.reserve(n);
    for (int32_t id : order) {
        const auto& t = triangles[size_t(id)];
        const Vec3& a = points[size_t(t[0])];
        tris_.push_back({a, points[size_t(t[1])] - a, points[size_t(t[2])] - a, id});
    }
}

template <bool kAny>
RayHit Bvh::trace(const Ray& ray) const {
    RayHit hit;
    hit.t = ray.maxT;
    if (nodes_.empty()) return hit;
    const Vec3 inverse = ray.direction.cwiseInverse();
    const auto enter = [&](const Node& n) {
        const Vec3 a = (n.lo - ray.origin).cwiseProduct(inverse), b = (n.hi - ray.origin).cwiseProduct(inverse);
        float near_ = 0, far_ = hit.t;
        for (int k = 0; k < 3; ++k) {
            // Escrito así, un NaN (rayo en el plano de la caja) no descarta nada.
            near_ = std::max(near_, std::min(a[k], b[k]));
            far_ = std::min(far_, std::max(a[k], b[k]) * 1.0000004f);
        }
        return near_ <= far_ ? near_ : std::numeric_limits<float>::infinity();
    };
    constexpr float kMiss = std::numeric_limits<float>::infinity();
    std::array<std::pair<int32_t, float>, 130> stack;
    size_t size = 0;
    if (const float t = enter(nodes_[0]); t < kMiss) stack[size++] = {0, t};
    while (size > 0) {
        const auto [index, distance] = stack[--size];
        if (distance > hit.t) continue;
        const Node& node = nodes_[size_t(index)];
        if (node.count > 0) {
            for (int32_t i = node.first; i < node.first + node.count; ++i) {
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
                if (t > 0 && t < hit.t) {
                    hit = {t, tri.id, u, v};
                    if constexpr (kAny) return hit;
                }
            }
            continue;
        }
        const int32_t left = index + 1, right = node.first;
        const float a = enter(nodes_[size_t(left)]), b = enter(nodes_[size_t(right)]);
        // El más cercano se visita antes: suele descartar al otro.
        if (a <= b) {
            if (b < kMiss) stack[size++] = {right, b};
            if (a < kMiss) stack[size++] = {left, a};
        } else {
            if (a < kMiss) stack[size++] = {left, a};
            if (b < kMiss) stack[size++] = {right, b};
        }
    }
    return hit;
}

RayHit Bvh::closest(const Ray& ray) const { return trace<false>(ray); }
bool Bvh::blocked(const Ray& ray) const { return bool(trace<true>(ray)); }

}  // namespace ff
