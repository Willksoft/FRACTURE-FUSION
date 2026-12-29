#include "ray_tree.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <tbb/parallel_invoke.h>

#include <algorithm>
#include <atomic>
#include <numeric>

namespace ff {
namespace {

float halfArea(const Vec3& lo, const Vec3& hi) {
    const Vec3 s = (hi - lo).cwiseMax(0.f);
    return s.x() * s.y() + s.y() * s.z() + s.z() * s.x();
}

bool finite(std::span<const Vec3> points, const std::array<int, 3>& t) {
    return points[size_t(t[0])].allFinite() && points[size_t(t[1])].allFinite() && points[size_t(t[2])].allFinite();
}

struct Box {
    Vec3 lo = Vec3::Constant(std::numeric_limits<float>::max()), hi = Vec3::Constant(std::numeric_limits<float>::lowest());
    void add(const Box& b) {
        lo = lo.cwiseMin(b.lo);
        hi = hi.cwiseMax(b.hi);
    }
    void add(const Vec3& p) {
        lo = lo.cwiseMin(p);
        hi = hi.cwiseMax(p);
    }
};

struct Branch {
    Box box;
    int32_t first = 0, count = 0;  ///< Triángulos que abarca.
    int32_t right = -1;            ///< Segundo hijo; el primero es el siguiente. -1 en las hojas.
};

/// Árbol de dos en dos. El sitio de cada rama no depende del orden en que se
/// calculen, así que las grandes se reparten entre los núcleos.
struct Builder {
    std::vector<Box> boxes;
    std::vector<Vec3> centers;
    std::vector<int32_t> order;
    std::vector<Branch> branches;

    static constexpr int kBins = 16, kLeaf = 4;

    void split(size_t at, int32_t first, int32_t count, int depth) {
        Branch& b = branches[at];
        b.first = first;
        b.count = count;
        Box spread;
        for (int32_t i = first; i < first + count; ++i) {
            b.box.add(boxes[size_t(order[size_t(i)])]);
            spread.add(centers[size_t(order[size_t(i)])]);
        }
        if (count <= kLeaf || depth > 60) return;
        const Vec3 size = spread.hi - spread.lo;
        int axis = -1, cut = 0;
        float best = std::numeric_limits<float>::max();
        const auto binOf = [&](int32_t t, int k) { return std::min(int((centers[size_t(t)][k] - spread.lo[k]) / size[k] * kBins), kBins - 1); };
        for (int k = 0; k < 3; ++k) {
            if (!(size[k] > 0) || !std::isfinite(size[k])) continue;
            std::array<Box, kBins> bins;
            std::array<int32_t, kBins> counts{};
            for (int32_t i = first; i < first + count; ++i) {
                const int32_t t = order[size_t(i)];
                const auto n = size_t(binOf(t, k));
                bins[n].add(boxes[size_t(t)]);
                ++counts[n];
            }
            std::array<float, kBins> above{};
            Box sweep;
            int32_t total = 0;
            const auto packs = [](int32_t n) { return float((n + 3) / 4); };
            for (size_t n = kBins - 1; n > 0; --n) {
                sweep.add(bins[n]);
                total += counts[n];
                above[n] = total ? halfArea(sweep.lo, sweep.hi) * packs(total) : 0;
            }
            sweep = {};
            total = 0;
            for (size_t n = 0; n + 1 < kBins; ++n) {
                sweep.add(bins[n]);
                total += counts[n];
                if (total == 0 || total == count) continue;
                const float cost = halfArea(sweep.lo, sweep.hi) * packs(total) + above[n + 1];
                if (cost < best) best = cost, axis = k, cut = int(n);
            }
        }
        int32_t middle = first + count / 2;  // todos en el mismo sitio: se parten por la mitad
        if (axis >= 0)
            middle = int32_t(std::partition(order.begin() + first, order.begin() + first + count, [&](int32_t t) { return binOf(t, axis) <= cut; }) - order.begin());
        const int32_t left = middle - first;
        b.right = int32_t(at) + 2 * left;
        const auto a = [&] { split(at + 1, first, left, depth + 1); };
        const auto c = [&] { split(at + 2 * size_t(left), middle, count - left, depth + 1); };
        if (count > 4096) tbb::parallel_invoke(a, c);
        else a(), c();
    }
};

}  // namespace

void RayTree::build(std::span<const Vec3> points, std::span<const std::array<int, 3>> triangles) {
    nodes_.clear();
    packs_.clear();
    const size_t n = triangles.size();
    if (n == 0) return;
    Builder b;
    b.boxes.resize(n);
    b.centers.resize(n);
    b.order.resize(n);
    std::iota(b.order.begin(), b.order.end(), 0);
    tbb::parallel_for(tbb::blocked_range<size_t>(0, n, 4096), [&](const tbb::blocked_range<size_t>& range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            for (int v : triangles[i]) b.boxes[i].add(points[size_t(v)]);
            // Un triángulo con puntos imposibles no choca con nada; aquí solo hay que ponerlo en algún sitio.
            if (!b.boxes[i].lo.allFinite() || !b.boxes[i].hi.allFinite() || !finite(points, triangles[i])) b.boxes[i].lo = b.boxes[i].hi = Vec3::Zero();
            b.centers[i] = (b.boxes[i].lo + b.boxes[i].hi) / 2;
        }
    });
    b.branches.resize(2 * n);
    b.split(0, 0, int32_t(n), 0);

    // De dos en dos a cuatro en cuatro: se abren primero las ramas más grandes.
    struct Pending {
        int32_t branch, node, slot;
    };
    std::vector<Pending> stack{{0, -1, 0}};
    while (!stack.empty()) {
        const Pending p = stack.back();
        stack.pop_back();
        const auto index = int32_t(nodes_.size());
        if (p.node >= 0) nodes_[size_t(p.node)].child[p.slot] = index;
        int32_t kids[4] = {p.branch, -1, -1, -1};
        int count = 1;
        while (count < 4) {
            int widest = -1;
            float area = -1;
            for (int k = 0; k < count; ++k) {
                const Branch& kid = b.branches[size_t(kids[k])];
                if (kid.right >= 0 && halfArea(kid.box.lo, kid.box.hi) > area) area = halfArea(kid.box.lo, kid.box.hi), widest = k;
            }
            if (widest < 0) break;
            const int32_t open = kids[widest];
            kids[widest] = open + 1;
            kids[count++] = b.branches[size_t(open)].right;
        }
        Node node{};
        for (int k = 0; k < 4; ++k) {
            node.packs[k] = -1;
            for (int axis = 0; axis < 3; ++axis) node.lo[axis][k] = 1e30f, node.hi[axis][k] = -1e30f;
            if (k >= count) continue;
            const Branch& kid = b.branches[size_t(kids[k])];
            if (kid.right >= 0) {
                node.packs[k] = 0;
                stack.push_back({kids[k], index, k});
                continue;
            }
            node.child[k] = ~int32_t(packs_.size());
            node.packs[k] = (kid.count + 3) / 4;
            for (int32_t i = 0; i < kid.count; i += 4) {
                Pack pack{};
                for (int32_t j = 0; j < 4; ++j) pack.id[j] = i + j < kid.count ? b.order[size_t(kid.first + i + j)] : -1;
                packs_.push_back(pack);
            }
        }
        nodes_.push_back(node);
    }
    fill(points, triangles);
    cost_ = refit();
}

void RayTree::fill(std::span<const Vec3> points, std::span<const std::array<int, 3>> triangles) {
    tbb::parallel_for(tbb::blocked_range<size_t>(0, packs_.size(), 2048), [&](const tbb::blocked_range<size_t>& range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            Pack& p = packs_[i];
            for (int j = 0; j < 4; ++j) {
                if (p.id[j] < 0) continue;
                const auto& t = triangles[size_t(p.id[j])];
                const bool real = finite(points, t);
                const Vec3 zero = Vec3::Zero(), a = real ? points[size_t(t[0])] : zero;
                const Vec3 ab = real ? Vec3(points[size_t(t[1])] - a) : zero, ac = real ? Vec3(points[size_t(t[2])] - a) : zero;
                for (int k = 0; k < 3; ++k) p.a[k][j] = a[k], p.ab[k][j] = ab[k], p.ac[k][j] = ac[k];
            }
        }
    });
}

float RayTree::refit() {
    // Los hijos van siempre detrás de su padre.
    double work = 0;
    float whole = 0;
    for (size_t i = nodes_.size(); i-- > 0;) {
        Node& n = nodes_[i];
        Box all;
        for (int k = 0; k < 4; ++k) {
            if (n.packs[k] < 0) continue;
            Box box;
            if (n.packs[k] == 0) {
                const Node& kid = nodes_[size_t(n.child[k])];
                for (int axis = 0; axis < 3; ++axis) {
                    box.lo[axis] = *std::min_element(kid.lo[axis], kid.lo[axis] + 4);
                    box.hi[axis] = *std::max_element(kid.hi[axis], kid.hi[axis] + 4);
                }
            } else
                for (int32_t j = 0; j < n.packs[k]; ++j) {
                    const Pack& p = packs_[size_t(~n.child[k] + j)];
                    for (int m = 0; m < 4; ++m) {
                        if (p.id[m] < 0) continue;
                        const Vec3 a(p.a[0][m], p.a[1][m], p.a[2][m]);
                        box.add(a);
                        box.add(Vec3(a + Vec3(p.ab[0][m], p.ab[1][m], p.ab[2][m])));
                        box.add(Vec3(a + Vec3(p.ac[0][m], p.ac[1][m], p.ac[2][m])));
                    }
                }
            // Un pelo más grandes: sumar los lados a la esquina redondea.
            const Vec3 margin = (box.lo.cwiseAbs().cwiseMax(box.hi.cwiseAbs())) * 2e-7f;
            box.lo -= margin;
            box.hi += margin;
            for (int axis = 0; axis < 3; ++axis) n.lo[axis][k] = box.lo[axis], n.hi[axis][k] = box.hi[axis];
            work += double(halfArea(box.lo, box.hi)) * std::max(n.packs[k], 1);
            all.add(box);
        }
        whole = halfArea(all.lo, all.hi);
    }
    return whole > 0 ? float(work / double(whole)) : 0;
}

void RayTree::move(std::span<const Vec3> points, std::span<const std::array<int, 3>> triangles) {
    if (nodes_.empty()) return build(points, triangles);
    fill(points, triangles);
    if (refit() > cost_ * 1.4f) build(points, triangles);
}

}  // namespace ff
