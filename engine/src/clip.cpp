#include "ff/clip.h"

#include <algorithm>

namespace ff {

void ClipMesh::clear() {
    points.clear();
    origin.clear();
    faces.clear();
    loopStart.assign(1, 0);
    vertices.clear();
}

bool Clipper::clip(const ClipMesh& mesh, const Plane& plane, bool cap, ClipMesh& out) {
    const size_t count = mesh.points.size();
    side_.resize(count);
    size_t outside = 0;
    for (size_t i = 0; i < count; ++i) {
        side_[i] = plane.normal.dot(mesh.points[i]) - plane.offset;
        outside += side_[i] > 0;
    }
    if (outside == 0) return false;
    out.clear();
    if (outside == count) return true;

    remap_.assign(count, -1);
    cutPoints_.clear();
    cutEdges_.clear();
    for (size_t face = 0; face < mesh.faces.size(); ++face) clipFace(mesh, face, out);
    if (cap) capCut(plane, out);
    return true;
}

int32_t Clipper::keepPoint(const ClipMesh& mesh, int32_t i, ClipMesh& out) {
    int32_t& target = remap_[size_t(i)];
    if (target < 0) {
        target = int32_t(out.points.size());
        out.points.push_back(mesh.points[size_t(i)]);
        out.origin.push_back(mesh.origin[size_t(i)]);
    }
    return target;
}

int32_t Clipper::cutPoint(const ClipMesh& mesh, int32_t i, int32_t j, ClipMesh& out) {
    // Las dos caras que comparten la arista obtienen el mismo punto, calculado
    // siempre en el mismo sentido.
    const int32_t a = std::min(i, j), b = std::max(i, j);
    const uint64_t key = uint64_t(uint32_t(a)) << 32 | uint32_t(b);
    const auto [it, isNew] = cutPoints_.try_emplace(key, int32_t(out.points.size()));
    if (isNew) {
        const double sa = side_[size_t(a)], sb = side_[size_t(b)], t = sa / (sa - sb);
        out.points.push_back(mesh.points[size_t(a)] + t * (mesh.points[size_t(b)] - mesh.points[size_t(a)]));
        out.origin.push_back(int32_t(sourcePointCount_ + history_.size()));
        history_.push_back({mesh.origin[size_t(a)], mesh.origin[size_t(b)], t});
    }
    return it->second;
}

void Clipper::clipFace(const ClipMesh& mesh, size_t face, ClipMesh& out) {
    const auto isOut = [&](int32_t i) { return side_[size_t(i)] > 0; };
    const ClipMesh::Face& source = mesh.faces[face];
    bool started = false;
    const auto startFace = [&] {
        if (!started) out.addFace(source.sourcePrim, source.normal);
        started = true;
    };

    size_t chainCount = 0;
    for (size_t l = size_t(source.firstLoop); l < mesh.loopEnd(face); ++l) {
        const auto loop = mesh.loop(l);
        const size_t n = loop.size();
        const auto outside = size_t(std::count_if(loop.begin(), loop.end(), isOut));
        if (outside == n) continue;
        if (outside == 0) {
            startFace();
            for (int32_t v : loop) out.vertices.push_back(keepPoint(mesh, v, out));
            out.closeLoop();
            continue;
        }
        size_t begin = 0;
        while (isOut(loop[begin]) || !isOut(loop[(begin + n - 1) % n])) ++begin;
        for (size_t k = 0; k < n; ++k) {
            const int32_t previous = loop[(begin + k + n - 1) % n], v = loop[(begin + k) % n],
                          following = loop[(begin + k + 1) % n];
            if (isOut(v)) continue;
            if (isOut(previous)) {
                if (chains_.size() == chainCount) chains_.emplace_back();
                Chain& chain = chains_[chainCount++];
                chain.vertices.assign(1, cutPoint(mesh, previous, v, out));
            }
            auto& vertices = chains_[chainCount - 1].vertices;
            vertices.push_back(keepPoint(mesh, v, out));
            if (isOut(following)) vertices.push_back(cutPoint(mesh, v, following, out));
        }
    }
    if (chainCount == 0) return;

    if (chainCount == 1) {
        chains_[0].next = 0;
    } else {
        // Varios tramos: los puntos de corte están alineados, y el interior de
        // la cara queda entre cada dos consecutivos. Cada salida enlaza con la
        // entrada vecina.
        struct Crossing {
            double along;
            size_t chain;
            bool isExit;
        };
        const Vec3d origin = out.points[size_t(chains_[0].vertices.front())];
        Vec3d direction = Vec3d::Zero();
        for (size_t c = 0; c < chainCount; ++c)
            for (int32_t v : {chains_[c].vertices.front(), chains_[c].vertices.back()})
                if (const Vec3d d = out.points[size_t(v)] - origin; d.squaredNorm() > direction.squaredNorm())
                    direction = d;
        std::vector<Crossing> crossings;
        for (size_t c = 0; c < chainCount; ++c) {
            crossings.push_back({direction.dot(out.points[size_t(chains_[c].vertices.front())] - origin), c, false});
            crossings.push_back({direction.dot(out.points[size_t(chains_[c].vertices.back())] - origin), c, true});
        }
        std::sort(crossings.begin(), crossings.end(), [](const Crossing& a, const Crossing& b) {
            if (a.along != b.along) return a.along < b.along;
            return a.chain != b.chain ? a.chain < b.chain : a.isExit < b.isExit;
        });
        // Si el redondeo altera el orden, la pila garantiza igualmente que cada
        // salida queda enlazada con una entrada y la cara sigue cerrada.
        std::vector<Crossing> pending;
        for (const Crossing& c : crossings) {
            if (pending.empty() || pending.back().isExit == c.isExit) {
                pending.push_back(c);
                continue;
            }
            const Crossing &exit = c.isExit ? c : pending.back(), &entry = c.isExit ? pending.back() : c;
            chains_[exit.chain].next = entry.chain;
            pending.pop_back();
        }
    }

    startFace();
    for (size_t first = 0; first < chainCount; ++first) {
        if (chains_[first].vertices.empty()) continue;
        size_t c = first;
        do {
            Chain& chain = chains_[c];
            out.vertices.insert(out.vertices.end(), chain.vertices.begin(), chain.vertices.end());
            const int32_t leave = chain.vertices.back();
            chain.vertices.clear();
            c = chain.next;
            // La tapa recorre esta arista en sentido contrario.
            const int32_t enter = c == first ? out.vertices[size_t(out.loopStart.back())] : chains_[c].vertices.front();
            cutEdges_.emplace_back(enter, leave);
        } while (c != first);
        out.closeLoop();
    }
}

void Clipper::capCut(const Plane& plane, ClipMesh& out) {
    if (cutEdges_.empty()) return;
    // En una malla cerrada, de cada punto del corte salen tantas aristas como
    // llegan. Al seguirlas siempre se vuelve al punto de partida.
    std::sort(cutEdges_.begin(), cutEdges_.end());
    std::vector<int32_t> pointOf;  // índice local -> punto de la malla
    std::vector<size_t> next, last;  // aristas sin usar que salen de cada punto
    for (size_t i = 0; i < cutEdges_.size(); ++i)
        if (pointOf.empty() || pointOf.back() != cutEdges_[i].first) {
            if (!next.empty()) last.push_back(i);
            pointOf.push_back(cutEdges_[i].first);
            next.push_back(i);
        }
    last.push_back(cutEdges_.size());

    out.addFace(-1, plane.normal);
    std::vector<size_t> path;
    std::vector<ptrdiff_t> positionInPath(pointOf.size(), -1);
    for (size_t start = 0; start < pointOf.size(); ++start) {
        path.assign(1, start);
        positionInPath[start] = 0;
        while (next[path.back()] < last[path.back()]) {
            const int32_t point = cutEdges_[next[path.back()]++].second;
            const auto target = size_t(std::lower_bound(pointOf.begin(), pointOf.end(), point) - pointOf.begin());
            if (const ptrdiff_t at = positionInPath[target]; at >= 0) {
                // Se ha cerrado un lazo; el camino continúa desde donde empezó.
                // Los de dos puntos van y vuelven por la misma arista: no encierran nada.
                if (path.size() - size_t(at) >= 3) {
                    for (size_t k = size_t(at); k < path.size(); ++k) out.vertices.push_back(pointOf[path[k]]);
                    out.closeLoop();
                }
                for (size_t k = size_t(at) + 1; k < path.size(); ++k) positionInPath[path[k]] = -1;
                path.resize(size_t(at) + 1);
            } else {
                positionInPath[target] = ptrdiff_t(path.size());
                path.push_back(target);
            }
        }
        for (size_t v : path) positionInPath[v] = -1;
    }
    if (size_t(out.faces.back().firstLoop) == out.loopCount()) out.faces.pop_back();
}

}  // namespace ff
