#include "screenplay/way.h"

#include "ff/cooker.h"

#include <algorithm>
#include <cmath>
#include <queue>

namespace ff::screenplay {
namespace {

constexpr float kBody = 0.30f;   ///< Con este sitio a cada lado se anda a gusto.
constexpr float kTight = 0.17f;  ///< Con menos se tropieza.

}  // namespace

std::shared_ptr<const Floor> Floor::of(const Place& place, const Registry& registry) {
    auto floor = std::make_shared<Floor>();
    Vec3 lo = place.walkMin.cwiseMin(place.door), hi = place.walkMax.cwiseMax(place.door);
    for (const Spot& s : place.stands) lo = lo.cwiseMin(s.at), hi = hi.cwiseMax(s.at);
    // De un asiento se puede salir también por detrás y por los lados.
    for (const Spot& s : place.seats) lo = lo.cwiseMin(s.at - Vec3(0.5f, 0, 0.5f)), hi = hi.cwiseMax(s.at + Vec3(0.5f, 0, 0.5f));
    floor->origin_ = Vec2(lo.x() - 0.1f, lo.z() - 0.1f);
    floor->width_ = std::clamp(int(std::ceil((hi.x() - lo.x() + 0.2f) / kCell)), 1, 600);
    floor->depth_ = std::clamp(int(std::ceil((hi.z() - lo.z() + 0.2f) / kCell)), 1, 600);
    // Lo ocupado se anota también un metro más allá, para saber lo cerca que queda.
    constexpr int kMargin = 20;
    const int wide = floor->width_ + 2 * kMargin, deep = floor->depth_ + 2 * kMargin;
    std::vector<uint8_t> taken(size_t(wide) * size_t(deep), 0);
    const auto mark = [&](const Vec3& p) {
        const int x = int(std::floor((p.x() - floor->origin_.x()) / kCell)) + kMargin, z = int(std::floor((p.z() - floor->origin_.y()) / kCell)) + kMargin;
        if (x >= 0 && z >= 0 && x < wide && z < deep) taken[size_t(z) * size_t(wide) + size_t(x)] = 1;
    };
    Cooker cooker;
    for (const Place::Thing& t : place.things) {
        if (t.type == "room" || t.type == "outdoors") continue;  // por ahí ya no se pasa: lo dicen los límites del sitio
        Graph g(registry);
        const NodeId id = g.addNode(t.type);
        for (const auto& [key, value] : t.params)
            if (registry.find(t.type)->findParam(key)) g.setParam(id, key, value);
        const auto made = cooker.cook(g, id).geometry;
        if (!made) continue;
        const auto& points = made->positions();
        const auto& starts = made->primStarts();
        const auto& corners = made->vertices();
        // Se tropieza con lo que queda entre el tobillo y la cabeza; una alfombra se pisa.
        const auto counts = [](const Vec3& p) { return p.y() > 0.06f && p.y() < 1.9f; };
        for (size_t f = 0; f + 1 < starts.size(); ++f)
            for (int32_t c = starts[f] + 1; c + 1 < starts[f + 1]; ++c) {
                const Vec3 &a = points[size_t(corners[size_t(starts[f])])], &b = points[size_t(corners[size_t(c)])], &d = points[size_t(corners[size_t(c) + 1])];
                const float longest = std::max({(b - a).norm(), (d - a).norm(), (d - b).norm()});
                const int steps = std::clamp(int(std::ceil(longest / (kCell * 0.7f))), 1, 200);
                for (int i = 0; i <= steps; ++i)
                    for (int j = 0; i + j <= steps; ++j)
                        if (const Vec3 p = a + (b - a) * (float(i) / float(steps)) + (d - a) * (float(j) / float(steps)); counts(p)) mark(p);
            }
    }
    floor->room_.assign(size_t(floor->width_) * size_t(floor->depth_), 1.f);
    std::vector<Eigen::Vector2i> full;
    for (int z = 0; z < deep; ++z)
        for (int x = 0; x < wide; ++x)
            if (taken[size_t(z) * size_t(wide) + size_t(x)]) full.emplace_back(x - kMargin, z - kMargin);
    for (const Eigen::Vector2i& c : full)
        for (int z = std::max(c.y() - kMargin, 0); z <= std::min(c.y() + kMargin, floor->depth_ - 1); ++z)
            for (int x = std::max(c.x() - kMargin, 0); x <= std::min(c.x() + kMargin, floor->width_ - 1); ++x) {
                float& r = floor->room_[floor->index(x, z)];
                r = std::min(r, std::max(0.f, (std::hypot(float(x - c.x()), float(z - c.y())) - 0.5f) * kCell));
            }
    return floor;
}

float Floor::room(const Vec3& at) const {
    const int x = int(std::floor((at.x() - origin_.x()) / kCell)), z = int(std::floor((at.z() - origin_.y()) / kCell));
    return x < 0 || z < 0 || x >= width_ || z >= depth_ ? 1.f : room_[index(x, z)];
}

float Floor::roomWith(const Vec3& at, const std::vector<Vec3>& people) const {
    float r = room(at);
    // Una persona ocupa lo suyo.
    for (const Vec3& p : people) r = std::min(r, std::max(0.f, Vec2(at.x() - p.x(), at.z() - p.z()).norm() - 0.25f));
    return r;
}

Vec3 Floor::clear(const Vec3& at, const std::vector<Vec3>& people) const {
    if (roomWith(at, people) >= kBody) return at;
    Vec3 best = at;
    float least = 1e9f;
    for (int z = 0; z < depth_; ++z)
        for (int x = 0; x < width_; ++x) {
            const Vec3 c = center(x, z);
            const float away = (c - Vec3(at.x(), 0, at.z())).norm();
            if (away < least && roomWith(c, people) >= kBody) least = away, best = Vec3(c.x(), at.y(), c.z());
        }
    return least < 1.5f ? best : at;
}

std::vector<Vec3> Floor::route(const Vec3& from, const Vec3& to, const std::vector<Vec3>& people) const {
    const auto cell = [&](const Vec3& p) {
        return Eigen::Vector2i(std::clamp(int(std::floor((p.x() - origin_.x()) / kCell)), 0, width_ - 1), std::clamp(int(std::floor((p.z() - origin_.y()) / kCell)), 0, depth_ - 1));
    };
    // Por donde se cabe de lado se pasa si no hay otra; por dentro de un mueble, nunca, salvo al
    // salir de un asiento o llegar a él, que se está pegado.
    const float leaving = roomWith(from, people), arriving = roomWith(to, people);
    const auto cost = [&](const Vec3& p) {
        const float r = roomWith(p, people);
        float least = 0.04f;
        if (Vec2(p.x() - from.x(), p.z() - from.z()).norm() < 0.35f) least = std::min(least, leaving - 0.03f);
        if (Vec2(p.x() - to.x(), p.z() - to.z()).norm() < 0.35f) least = std::min(least, arriving - 0.03f);
        if (r < least) return 1e6f;
        const float lack = std::max(0.f, (kBody - r) / kBody);
        return 1 + 6 * lack * lack + (r < kTight ? 40 * (kTight - r) / kTight : 0.f);
    };
    const auto walk = [&](const Vec3& a, const Vec3& b) {  // lo que cuesta ir recto
        const float length = (b - a).norm();
        const int steps = std::max(1, int(std::ceil(length / (kCell * 0.5f))));
        float sum = 0;
        for (int i = 0; i <= steps; ++i) sum += cost(a + (b - a) * (float(i) / float(steps)));
        return sum / float(steps + 1) * length;
    };
    const Vec3 a(from.x(), 0, from.z()), b(to.x(), 0, to.z());
    if (walk(a, b) <= (b - a).norm() * 1.05f) return {to};
    const Eigen::Vector2i start = cell(a), goal = cell(b);
    std::vector<float> price(room_.size());
    for (int z = 0; z < depth_; ++z)
        for (int x = 0; x < width_; ++x) price[index(x, z)] = cost(center(x, z));
    std::vector<float> best(room_.size(), 1e30f);
    std::vector<int> back(room_.size(), -1);
    using Open = std::pair<float, int>;
    std::priority_queue<Open, std::vector<Open>, std::greater<>> open;
    const auto ahead = [&](int x, int z) { return std::hypot(float(x - goal.x()), float(z - goal.y())); };
    best[index(start.x(), start.y())] = 0;
    open.emplace(ahead(start.x(), start.y()), int(index(start.x(), start.y())));
    const int last = int(index(goal.x(), goal.y()));
    while (!open.empty()) {
        const auto [guess, at] = open.top();
        open.pop();
        if (at == last) break;
        const int x = at % width_, z = at / width_;
        if (guess > best[size_t(at)] + ahead(x, z) + 1e-3f) continue;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const int u = x + dx, v = z + dz;
                if ((!dx && !dz) || u < 0 || v < 0 || u >= width_ || v >= depth_) continue;
                const size_t k = index(u, v);
                const float g = best[size_t(at)] + std::hypot(float(dx), float(dz)) * price[k];
                if (g < best[k]) best[k] = g, back[k] = at, open.emplace(g + ahead(u, v), int(k));
            }
    }
    if (best[size_t(last)] > 1e5f) return {to};
    std::vector<Vec3> path{b};
    for (int at = back[size_t(last)]; at >= 0; at = back[size_t(at)]) path.push_back(center(at % width_, at / width_));
    path.back() = a;
    std::reverse(path.begin(), path.end());
    // Se quitan los puntos de más: quedan las esquinas.
    std::vector<Vec3> out;
    for (size_t i = 0; i + 1 < path.size();) {
        size_t next = i + 1;
        float along = (path[i + 1] - path[i]).norm() * cost(path[i + 1]);
        for (size_t j = i + 2; j < path.size(); ++j) {
            along += (path[j] - path[j - 1]).norm() * cost(path[j]);
            if (walk(path[i], path[j]) <= along * 1.02f) next = j;
        }
        out.push_back(path[next]);
        i = next;
    }
    out.back() = to;
    // Y los que caen en una recta.
    for (size_t i = 0; i + 1 < out.size();) {
        const Vec3 before = i ? out[i - 1] : a, line = out[i + 1] - before;
        const Vec3 off = out[i] - before, aside = off - line * (off.dot(line) / std::max(line.squaredNorm(), 1e-6f));
        if (Vec2(aside.x(), aside.z()).norm() < 0.02f) out.erase(out.begin() + std::ptrdiff_t(i));
        else ++i;
    }
    return out;
}

}  // namespace ff::screenplay
