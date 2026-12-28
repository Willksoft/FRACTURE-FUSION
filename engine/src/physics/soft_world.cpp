#include "physics/soft_world.h"

#include "ff/mesh_ops.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace ff {

// --- Obstáculo ----------------------------------------------------------------

void SoftObstacle::set(const Geometry& now) {
    if (now.primCount() == 0) {
        nearest_.reset();
        shape_ = {};
        return;
    }
    const bool same = nearest_ && now.pointCount() == to_.size() && now.vertices() == shape_.vertices();
    from_ = same ? to_ : now.positions();
    to_ = now.positions();
    moving_ = from_ != to_;
    shape_ = now;
    if (same) shape_.editPositions() = from_;  // Todavía no se ha movido.
    if (!same) {
        const TriMesh mesh = triangulate(now);
        tris_.assign(mesh.tris.begin(), mesh.tris.end());
        closed_ = isClosed(mesh.tris);
        nearest_.reset();
    }
}

void SoftObstacle::move(float t) {
    if (shape_.primCount() == 0) return;
    previous_ = nearest_ ? shape_.positions() : from_;
    if (nearest_ && !moving_) {
        // Quieto: basta con lo que ya se preparó.
        if (previous_ == to_) return;
    }
    auto& p = shape_.editPositions();
    parallelFor(p.size(), 4096, [&](size_t i) { p[i] = from_[i] + (to_[i] - from_[i]) * t; });
    nearest_.emplace(shape_);
    normals_ = pointNormals(shape_);
    bounds_ = shape_.bounds();
}

std::optional<SoftObstacle::Touch> SoftObstacle::touch(const Vec3& p, const Vec3& before, float thickness) const {
    // Una lámina no tiene interior: solo cuenta lo que se ha acercado a ella.
    const float reach = thickness + (closed_ ? 0 : (p - before).norm());
    if (((bounds_.min.array() - reach) > p.array()).any() || ((bounds_.max.array() + reach) < p.array()).any()) return {};
    const Nearest::Surface s = nearest_->surface(p);
    if (s.prim < 0) return {};
    const auto corner = [&](const std::vector<Vec3>& from, int k) -> const Vec3& { return from[size_t(s.points[size_t(k)])]; };
    const auto mix = [&](const std::vector<Vec3>& from) {
        return Vec3(corner(from, 0) * s.weights.x() + corner(from, 1) * s.weights.y() + corner(from, 2) * s.weights.z());
    };
    const std::vector<Vec3>& points = shape_.positions();
    const Vec3 face = (corner(points, 1) - corner(points, 0)).cross(corner(points, 2) - corner(points, 0)).normalized();
    const Vec3 away = p - s.position;
    const float gap = away.norm();
    Touch t;
    t.motion = s.position - mix(previous_);
    if (closed_) {
        // En las aristas, la normal de una sola cara engaña sobre qué lado es fuera.
        const bool onFace = s.weights.minCoeff() > 1e-4f;
        const bool outside = away.dot(onFace ? face : mix(normals_)) >= 0;
        t.distance = outside ? gap : -gap;
        t.normal = gap > 1e-6f ? Vec3(away * ((outside ? 1 : -1) / gap)) : face;
    } else {
        const Vec3 was = before + t.motion - s.position;
        const float side = was.dot(face) >= 0 ? 1.f : -1.f, now = away.dot(face) * side;
        if (gap > reach) return {};
        t.distance = now >= 0 ? gap : -gap;
        t.normal = now >= 0 && gap > 1e-6f ? Vec3(away / gap) : Vec3(face * side);
    }
    if (t.distance >= thickness || !t.normal.allFinite()) return {};
    return t;
}

// --- Tela ----------------------------------------------------------------------

void SoftWorld::buildCloth() {
    links.clear();
    tris.clear();
    std::vector<double> mass(x.size(), 0);
    std::map<std::pair<int32_t, int32_t>, std::array<int32_t, 2>> across;  // arista -> punto de enfrente en cada cara
    const auto link = [&](int32_t a, int32_t b, float compliance, bool edge) {
        const float length = (rest[size_t(a)] - rest[size_t(b)]).norm();
        if (a != b && length > 1e-9f) links.push_back({a, b, length, compliance, edge});
    };
    const float soft = stretch * stretch * 0.01f;
    const float fold = bend > 0 ? std::pow(10.f, -1 - 5 * bend) : -1;
    for (size_t f = 0; f + 1 < starts.size(); ++f) {
        const auto first = size_t(starts[f]), n = size_t(starts[f + 1]) - first;
        const int32_t* p = &corners[first];
        for (size_t k = 2; k < n; ++k) {
            tris.push_back({p[0], p[k - 1], p[k]});
            const double area = 0.5 * double((rest[size_t(p[k - 1])] - rest[size_t(p[0])]).cross(rest[size_t(p[k])] - rest[size_t(p[0])]).norm());
            for (int32_t v : tris.back()) mass[size_t(v)] += area * double(density) / 3;
        }
        for (size_t k = 0; k < n; ++k) {
            const auto [a, b] = std::minmax(p[k], p[(k + 1) % n]);
            // Enfrente queda el siguiente punto de la cara: en un cuadrado, el
            // enlace que sale resiste el doblez a lo largo de la tela.
            const auto [it, isNew] = across.try_emplace({a, b}, std::array<int32_t, 2>{p[(k + 2) % n], -1});
            if (!isNew && it->second[1] < 0) it->second[1] = p[(k + n - 1) % n];
        }
        // Las diagonales impiden que un cuadrado se convierta en un rombo.
        for (size_t k = 0; n > 3 && k + 2 < n; ++k) link(p[k], p[k + 2], soft * 4 + 1e-4f, false);
        if (n == 4) link(p[1], p[3], soft * 4 + 1e-4f, false);
    }
    for (const auto& [edge, opposite] : across) {
        link(edge.first, edge.second, soft, true);
        if (fold >= 0 && opposite[1] >= 0) link(opposite[0], opposite[1], fold, false);
    }
    held_.resize(x.size(), 0);
    for (size_t i = 0; i < x.size(); ++i) w[i] = held_[i] || !(mass[i] > 0) ? 0 : float(1 / mass[i]);
}

void SoftWorld::releaseAll() {
    std::fill(held_.begin(), held_.end(), char(0));
    if (!starts.empty()) buildCloth();
}

bool SoftWorld::tearApart(float limit) {
    std::vector<std::pair<float, size_t>> over;
    for (size_t i = 0; i < links.size(); ++i)
        if (links[i].edge)
            if (const float s = (x[size_t(links[i].a)] - x[size_t(links[i].b)]).norm() / links[i].rest - 1; s > limit)
                over.emplace_back(-s, i);
    if (over.empty()) return false;
    std::sort(over.begin(), over.end());
    std::vector<std::vector<size_t>> facesOf(x.size());
    for (size_t f = 0; f + 1 < starts.size(); ++f)
        for (int32_t k = starts[f]; k < starts[f + 1]; ++k) facesOf[size_t(corners[size_t(k)])].push_back(f);
    std::vector<char> done(x.size(), 0);
    const size_t old = x.size();
    for (const auto& [strain, i] : over) {
        const Link l = links[i];
        // La tela se abre en un extremo: las caras de un lado se llevan una copia del punto.
        for (const auto& [at, other] : {std::pair{l.a, l.b}, std::pair{l.b, l.a}}) {
            const auto p = size_t(at);
            if (done[p] || done[size_t(other)]) continue;
            const Vec3 direction = x[size_t(other)] - x[p];
            std::vector<size_t> ahead;
            for (size_t f : facesOf[p]) {
                Vec3 middle = Vec3::Zero();
                for (int32_t k = starts[f]; k < starts[f + 1]; ++k) middle += x[size_t(corners[size_t(k)])];
                if ((middle / float(starts[f + 1] - starts[f]) - x[p]).dot(direction) > 0) ahead.push_back(f);
            }
            if (ahead.empty() || ahead.size() == facesOf[p].size()) continue;
            const auto copy = int32_t(x.size());
            for (size_t f : ahead)
                for (int32_t k = starts[f]; k < starts[f + 1]; ++k)
                    if (corners[size_t(k)] == at) corners[size_t(k)] = copy;
            const auto repeat = [p](auto& list) {
                const auto value = list[p];
                list.push_back(value);
            };
            repeat(x), repeat(v), repeat(rest), repeat(goal), repeat(w), repeat(radius), repeat(row), repeat(before_);
            held_.push_back(0);
            done[p] = done[size_t(other)] = 1;
            break;
        }
    }
    if (x.size() == old) return false;
    buildCloth();
    return true;
}

// --- Paso ------------------------------------------------------------------------

void SoftWorld::pushFromAir(float dt, const SoftSettings& s) {
    if (tris.empty() || (s.airDrag <= 0 && s.inflate <= 0)) return;
    for (const auto& t : tris) {
        const auto a = size_t(t[0]), b = size_t(t[1]), c = size_t(t[2]);
        const Vec3 normal = (x[b] - x[a]).cross(x[c] - x[a]);  // mide el doble del área
        const float size = normal.norm();
        if (!(size > 1e-12f)) continue;
        const Vec3 n = normal / size, air = s.wind - (v[a] + v[b] + v[c]) / 3;
        const Vec3 along = air - n * air.dot(n);
        Vec3 push = (n * air.dot(n) + along * 0.1f) * (s.airDrag * size / 2 * (1 + air.norm())) + normal * (s.inflate / 2);
        for (size_t i : {a, b, c}) {
            Vec3 change = push / 3 * dt * w[i];
            // El aire nunca frena más de lo que se mueve.
            if (s.inflate <= 0 && change.norm() > air.norm()) change *= air.norm() / change.norm();
            v[i] += change;
        }
    }
}

void SoftWorld::solveLinks(float dt) {
    const float scale = 1 / (dt * dt);
    force_.assign(links.size(), 0);
    const auto solve = [&](size_t i) {
        const Link& l = links[i];
        const auto a = size_t(l.a), b = size_t(l.b);
        const float sum = w[a] + w[b], give = l.compliance * scale;
        if (sum <= 0) return;
        const Vec3 d = x[a] - x[b];
        const float length = d.norm();
        if (!(length > 1e-9f)) return;
        const float change = -(length - l.rest + give * force_[i]) / (sum + give);
        force_[i] += change;
        const Vec3 move = d * (change / length);
        x[a] += move * w[a];
        x[b] -= move * w[b];
    };
    // De ida y vuelta: recorrerlos en un solo sentido añade energía a los
    // materiales duros y la simulación acaba por estallar.
    for (size_t i = 0; i < links.size(); ++i) solve(i);
    for (size_t i = links.size(); i-- > 0;) solve(i);
}

void SoftWorld::keepVolume() {
    // Los enlaces solo miden longitudes: no notan que un cubo se ha dado la vuelta.
    constexpr float kLeast = 0.5f;
    for (const Cell& cell : cells) {
        std::array<Vec3, 4> pull;
        const auto p = [&](size_t k) -> Vec3& { return x[size_t(cell.nodes[k])]; };
        const Vec3 a = p(1) - p(0), b = p(2) - p(0), c = p(3) - p(0);
        const float missing = kLeast * cell.volume - a.cross(b).dot(c);
        if (missing <= 0) continue;
        pull[1] = b.cross(c), pull[2] = c.cross(a), pull[3] = a.cross(b);
        pull[0] = -(pull[1] + pull[2] + pull[3]);
        float sum = 0;
        for (size_t k = 0; k < 4; ++k) sum += w[size_t(cell.nodes[k])] * pull[k].squaredNorm();
        // Cerca de quedar plano, la dirección no es fiable: se corrige poco a poco.
        const float step = missing / std::max(sum, 1e-20f), edge = std::cbrt(cell.volume);
        for (size_t k = 0; k < 4; ++k) {
            Vec3 move = pull[k] * (step * w[size_t(cell.nodes[k])]);
            if (const float l = move.norm(); l > 0.1f * edge) move *= 0.1f * edge / l;
            p(k) += move;
        }
    }
}

void SoftWorld::yield(float dt, float plastic) {
    constexpr float kElastic = 0.06f;
    const float rate = 1 - std::exp(-60 * plastic * dt);
    for (Link& l : links) {
        const float strain = (x[size_t(l.a)] - x[size_t(l.b)]).norm() / l.rest - 1, extra = std::abs(strain) - kElastic;
        if (extra > 0) l.rest *= 1 + std::copysign(std::min(extra, 0.5f) * rate, strain);
    }
}

void SoftWorld::collide(const SoftSettings& s, const SoftObstacle& obstacle, const std::stop_token& stop) {
    const bool cloth = skin.empty();
    const size_t count = cloth ? x.size() : skin.size();
    struct Contact {
        Vec3 normal, motion, at;
        float depth = 0;
    };
    std::vector<std::array<Contact, 2>> contacts(count);
    const auto blend = [&](const std::vector<Vec3>& from, size_t i) {
        if (cloth) return from[i];
        Vec3 sum = Vec3::Zero();
        for (size_t k = 0; k < 8; ++k) sum += from[size_t(skin[i].nodes[k])] * skin[i].weights[k];
        return sum;
    };
    parallelFor(count, 256, [&](size_t i) {
        if (stop.stop_requested()) return;
        const Vec3 p = blend(x, i), was = blend(before_, i);
        if (s.ground && p.y() < s.groundHeight + s.thickness)
            contacts[i][0] = {Vec3::UnitY(), Vec3::Zero(), p, s.groundHeight + s.thickness - p.y()};
        if (!obstacle.empty())
            if (const auto t = obstacle.touch(p, was, s.thickness)) contacts[i][1] = {t->normal, t->motion, p, s.thickness - t->distance};
    });
    for (size_t i = 0; i < count; ++i)
        for (const Contact& c : contacts[i]) {
            if (c.depth <= 0) continue;
            // Los puntos vecinos mueven las mismas partículas: se cuenta lo que ya han corregido.
            const Vec3 now = blend(x, i);
            const float depth = c.depth - (now - c.at).dot(c.normal);
            if (depth <= 0) continue;
            const Vec3 slide = now - blend(before_, i) - c.motion, along = slide - c.normal * slide.dot(c.normal);
            // Lo que ya estaba dentro al empezar el paso sale sin ganar velocidad.
            const float old = std::clamp(depth + slide.dot(c.normal), 0.f, depth);
            const Vec3 calm = c.normal * old;
            Vec3 move = c.normal * (depth - old);
            if (const float length = along.norm(); length > 1e-9f) move -= along * std::min(1.f, s.friction * depth / length);
            if (cloth) {
                if (w[i] <= 0) continue;
                x[i] += calm + move;
                before_[i] += calm;
                continue;
            }
            float total = 0;
            for (size_t k = 0; k < 8; ++k)
                total += w[size_t(skin[i].nodes[k])] * skin[i].weights[k] * skin[i].weights[k];
            if (!(total > 0)) continue;
            // A cada una según su masa: de otro modo el choque crearía energía.
            for (size_t k = 0; k < 8; ++k)
                if (const auto n = size_t(skin[i].nodes[k]); w[n] > 0) {
                    const float part = w[n] * skin[i].weights[k] / total;
                    x[n] += (calm + move) * part;
                    before_[n] += calm * part;
                }
        }
}

void SoftWorld::separate(const std::stop_token& stop) {
    constexpr size_t kMostNeighbours = 200;
    float largest = 0;
    std::vector<int32_t> active;
    for (size_t i = 0; i < x.size(); ++i)
        if (radius[i] > 0) largest = std::max(largest, radius[i]), active.push_back(int32_t(i));
    if (active.size() < 2) return;
    // Cuadrícula sin límites: las celdas se reparten en una tabla.
    const float cell = 2 * largest;
    size_t size = 1;
    while (size < active.size() * 2) size *= 2;
    const auto key = [&](const Eigen::Vector3i& c) {
        return size_t((uint32_t(c.x()) * 92837111u) ^ (uint32_t(c.y()) * 689287499u) ^ (uint32_t(c.z()) * 283923481u)) & (size - 1);
    };
    const auto cellOf = [&](const Vec3& p) {
        return Eigen::Vector3i((p / cell).array().floor().cwiseMax(-1e9f).cwiseMin(1e9f).matrix().cast<int>());
    };
    std::vector<int32_t> begin(size + 1, 0), list(active.size());
    std::vector<size_t> where(active.size());
    for (size_t i = 0; i < active.size(); ++i) ++begin[(where[i] = key(cellOf(x[size_t(active[i])]))) + 1];
    for (size_t i = 0; i < size; ++i) begin[i + 1] += begin[i];
    std::vector<int32_t> next(begin.begin(), begin.end() - 1);
    for (size_t i = 0; i < active.size(); ++i) list[size_t(next[where[i]]++)] = active[i];

    std::vector<std::vector<std::pair<int32_t, float>>> close(active.size());
    parallelFor(active.size(), 256, [&](size_t k) {
        if (stop.stop_requested()) return;
        const auto i = size_t(active[k]);
        const Eigen::Vector3i c = cellOf(x[i]);
        std::array<size_t, 27> seen;
        size_t count = 0;
        for (int n = 0; n < 27; ++n) {
            const size_t bucket = key(c + Eigen::Vector3i(n % 3 - 1, n / 3 % 3 - 1, n / 9 - 1));
            // Dos celdas pueden caer en el mismo sitio de la tabla.
            if (std::find(seen.begin(), seen.begin() + ptrdiff_t(count), bucket) != seen.begin() + ptrdiff_t(count)) continue;
            seen[count++] = bucket;
            for (int32_t e = begin[bucket]; e < begin[bucket + 1] && close[k].size() < kMostNeighbours; ++e) {
                const auto j = size_t(list[size_t(e)]);
                if (j <= i || (!body.empty() && body[i] == body[j])) continue;
                float reach = radius[i] + radius[j];
                // Los vecinos en la tela ya están más cerca que eso.
                if (body.empty()) reach = std::min(reach, (rest[i] - rest[j]).norm());
                if ((x[i] - x[j]).squaredNorm() < reach * reach) close[k].emplace_back(int32_t(j), reach);
            }
        }
        std::sort(close[k].begin(), close[k].end());
    });
    for (size_t k = 0; k < active.size(); ++k)
        for (const auto& [j, reach] : close[k]) {
            const auto a = size_t(active[k]), b = size_t(j);
            const float sum = w[a] + w[b];
            const Vec3 d = x[a] - x[b];
            const float length = d.norm();
            if (sum <= 0 || !(length > 1e-9f) || length >= reach) continue;
            const Vec3 n = d / length;
            const Vec3 slide = (x[a] - before_[a]) - (x[b] - before_[b]), along = slide - n * slide.dot(n);
            const float old = std::clamp(reach - length + slide.dot(n), 0.f, reach - length);
            const Vec3 calm = n * old;
            Vec3 move = n * (reach - length - old);
            if (const float l = along.norm(); l > 1e-9f) move -= along * std::min(0.5f, 0.3f * (reach - length) / l);
            x[a] += (move + calm) * (w[a] / sum);
            x[b] -= (move + calm) * (w[b] / sum);
            before_[a] += calm * (w[a] / sum);
            before_[b] -= calm * (w[b] / sum);
        }
}

void SoftWorld::step(float seconds, const SoftSettings& s, SoftObstacle& obstacle, std::stop_token stop) {
    held_.resize(x.size(), 0);
    if (goal.empty()) goal = x;
    for (size_t i = 0; i < x.size(); ++i)
        if (w[i] <= 0) held_[i] = 1;
    const std::vector<Vec3> from = x;
    const float dt = seconds / float(s.substeps), keep = std::exp(-s.damping * dt);
    for (int n = 0; n < s.substeps; ++n) {
        if (stop.stop_requested()) return;
        const float t = float(n + 1) / float(s.substeps);
        obstacle.move(t);
        pushFromAir(dt, s);
        before_ = x;
        for (size_t i = 0; i < x.size(); ++i) {
            if (w[i] > 0) {
                v[i] += s.gravity * dt;
                x[i] += v[i] * dt;
            } else if (i < from.size()) {
                x[i] = from[i] + (goal[i] - from[i]) * t;
            }
        }
        solveLinks(dt);
        keepVolume();
        if (s.plastic > 0) yield(dt, s.plastic);
        if (s.selfCollide) separate(stop);
        collide(s, obstacle, stop);
        for (size_t i = 0; i < x.size(); ++i) v[i] = (x[i] - before_[i]) / dt * keep;
        if (s.tear > 0) tearApart(s.tear);
    }
}

}  // namespace ff
