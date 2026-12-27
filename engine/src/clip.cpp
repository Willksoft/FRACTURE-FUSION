#include "ff/clip.h"

#include <algorithm>

namespace ff {

Clipper::Clipper(size_t sourcePointCount) : sourcePointCount_(sourcePointCount) {}

bool Clipper::clip(const ClipMesh& mesh, const Plane& plane, bool cap, ClipMesh& out) {
    const size_t count = mesh.points.size();
    side_.resize(count);
    size_t outside = 0;
    for (size_t i = 0; i < count; ++i) {
        side_[i] = plane.normal.dot(mesh.points[i]) - plane.offset;
        outside += side_[i] > 0;
    }
    if (outside == 0) return false;
    out.points.clear();
    out.origin.clear();
    out.tris.clear();
    out.sourcePrim.clear();
    if (outside == count) return true;

    remap_.assign(count, -1);
    cutPoints_.clear();
    cutEdges_.clear();
    const auto keep = [&](int i) {
        int32_t& target = remap_[size_t(i)];
        if (target < 0) {
            target = int32_t(out.points.size());
            out.points.push_back(mesh.points[size_t(i)]);
            out.origin.push_back(mesh.origin[size_t(i)]);
        }
        return int(target);
    };
    // Los dos triángulos que comparten una arista obtienen el mismo punto de corte.
    const auto cut = [&](int i, int j) {
        const int a = std::min(i, j), b = std::max(i, j);
        const uint64_t key = uint64_t(uint32_t(a)) << 32 | uint32_t(b);
        const auto [it, isNew] = cutPoints_.try_emplace(key, int32_t(out.points.size()));
        if (isNew) {
            const double sa = side_[size_t(a)], sb = side_[size_t(b)], t = sa / (sa - sb);
            out.points.push_back(mesh.points[size_t(a)] + t * (mesh.points[size_t(b)] - mesh.points[size_t(a)]));
            out.origin.push_back(int32_t(sourcePointCount_ + history_.size()));
            history_.push_back({mesh.origin[size_t(a)], mesh.origin[size_t(b)], t});
        }
        return int(it->second);
    };
    const auto isOut = [&](int i) { return side_[size_t(i)] > 0; };

    for (size_t f = 0; f < mesh.tris.size(); ++f) {
        const Triangle& t = mesh.tris[f];
        const int out3 = isOut(t[0]) + isOut(t[1]) + isOut(t[2]);
        if (out3 == 3) continue;
        const auto emit = [&](int a, int b, int c) {
            out.tris.push_back({a, b, c});
            out.sourcePrim.push_back(mesh.sourcePrim[f]);
        };
        if (out3 == 0) {
            const int a = keep(t[0]), b = keep(t[1]), c = keep(t[2]);
            emit(a, b, c);
            continue;
        }
        // Se empieza por un vértice conservado que venga de uno descartado.
        size_t first = 0;
        while (isOut(t[first]) || !isOut(t[(first + 2) % 3])) ++first;
        const int p = t[first], q = t[(first + 1) % 3], r = t[(first + 2) % 3];
        const int enter = cut(r, p), a = keep(p);
        int leave;
        if (out3 == 2) {
            leave = cut(p, q);
            emit(a, leave, enter);
        } else {
            const int b = keep(q);
            leave = cut(q, r);
            // El cuadrilátero a-b-leave-enter se parte por su diagonal corta.
            const auto& pts = out.points;
            if ((pts[size_t(a)] - pts[size_t(leave)]).squaredNorm() <= (pts[size_t(b)] - pts[size_t(enter)]).squaredNorm()) {
                emit(a, b, leave);
                emit(a, leave, enter);
            } else {
                emit(a, b, enter);
                emit(b, leave, enter);
            }
        }
        cutEdges_.emplace_back(enter, leave);  // recorrida al revés: es el borde de la tapa
    }
    if (cap) capCut(plane, out);
    return true;
}

void Clipper::capCut(const Plane& plane, ClipMesh& out) {
    if (cutEdges_.empty()) return;
    // En una malla cerrada, de cada punto del corte salen tantas aristas como
    // llegan. Al seguirlas siempre se vuelve al punto de partida.
    std::sort(cutEdges_.begin(), cutEdges_.end());
    std::vector<int> pointOf;  // índice local -> punto de la malla
    for (const auto& edge : cutEdges_)
        if (pointOf.empty() || pointOf.back() != edge.first) pointOf.push_back(edge.first);
    const auto localOf = [&](int point) {
        return int(std::lower_bound(pointOf.begin(), pointOf.end(), point) - pointOf.begin());
    };
    std::vector<size_t> next(pointOf.size() + 1, 0);  // primera arista sin usar de cada punto
    for (const auto& edge : cutEdges_) ++next[size_t(localOf(edge.first)) + 1];
    for (size_t i = 1; i < next.size(); ++i) next[i] += next[i - 1];
    const std::vector<size_t> last(next.begin() + 1, next.end());

    std::vector<std::vector<int>> loops;
    std::vector<int> path, positionInPath(pointOf.size(), -1);
    for (size_t start = 0; start < pointOf.size(); ++start) {
        while (next[start] < last[start]) {
            path.assign(1, int(start));
            positionInPath[start] = 0;
            while (!path.empty()) {
                const auto current = size_t(path.back());
                if (next[current] == last[current]) {  // borde abierto: no se puede tapar
                    for (int v : path) positionInPath[size_t(v)] = -1;
                    path.clear();
                    break;
                }
                const int target = localOf(cutEdges_[next[current]++].second);
                if (size_t(target) >= pointOf.size()) {
                    for (int v : path) positionInPath[size_t(v)] = -1;
                    path.clear();
                    break;
                }
                if (const int at = positionInPath[size_t(target)]; at >= 0) {
                    // Se ha cerrado un lazo; lo que quede delante continúa.
                    loops.emplace_back(path.begin() + at, path.end());
                    for (size_t k = size_t(at); k < path.size(); ++k) positionInPath[size_t(path[k])] = -1;
                    path.resize(size_t(at));
                    if (path.empty()) break;
                }
                positionInPath[size_t(target)] = int(path.size());
                path.push_back(target);
            }
        }
    }

    Vec3d u, v;
    planeBasis(plane.normal, u, v);
    std::vector<Vec2d> flat;
    flat.reserve(pointOf.size());
    const Vec3d reference = out.points[size_t(pointOf[0])];
    for (int p : pointOf) {
        const Vec3d d = out.points[size_t(p)] - reference;
        flat.emplace_back(d.dot(u), d.dot(v));
    }
    for (const auto& t : triangulateLoops(flat, loops)) {
        out.tris.push_back({pointOf[size_t(t[0])], pointOf[size_t(t[1])], pointOf[size_t(t[2])]});
        out.sourcePrim.push_back(-1);
    }
}

}  // namespace ff
