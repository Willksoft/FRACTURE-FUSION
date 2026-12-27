#include "ff/polygon.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace ff {
namespace {

double cross(const Vec2d& a, const Vec2d& b, const Vec2d& c) {
    return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
}

class Triangulator {
public:
    Triangulator(std::span<const Vec2d> points, const std::vector<std::vector<int>>& loops)
        : pts_(points), loops_(loops) {
        Vec2d lo = Vec2d::Constant(std::numeric_limits<double>::max()), hi = -lo;
        for (const auto& loop : loops)
            for (int v : loop) {
                lo = lo.cwiseMin(pts_[size_t(v)]);
                hi = hi.cwiseMax(pts_[size_t(v)]);
            }
        eps_ = loops.empty() ? 0.0 : 1e-13 * (hi - lo).squaredNorm();
    }

    std::vector<LoopGroup> groups() const {
        std::vector<LoopGroup> result;
        std::vector<double> areas;
        std::vector<size_t> holes;
        for (size_t i = 0; i < loops_.size(); ++i) {
            if (loops_[i].size() < 3) continue;
            const double a = area(loops_[i]);
            if (a < -eps_) {
                holes.push_back(i);
            } else {
                result.push_back({i, {}});
                areas.push_back(a);
            }
        }
        const size_t outerCount = result.size();
        for (size_t hole : holes) {
            const Vec2d& p = at(loops_[hole], rightmost(loops_[hole]));
            size_t best = outerCount;
            for (size_t k = 0; k < outerCount; ++k)
                if (areas[k] > eps_ && contains(loops_[result[k].outer], p) &&
                    (best == outerCount || areas[k] < areas[best]))
                    best = k;
            if (best < outerCount)
                result[best].holes.push_back(hole);
            else
                result.push_back({hole, {}});
        }
        return result;
    }

    std::vector<Triangle> run() {
        for (auto& [outer, holes] : groups()) {
            std::sort(holes.begin(), holes.end(), [&](size_t a, size_t b) {
                return at(loops_[a], rightmost(loops_[a])).x() > at(loops_[b], rightmost(loops_[b])).x();
            });
            std::vector<int> contour = loops_[outer];
            for (size_t hole : holes) bridge(contour, loops_[hole]);
            clipEars(contour);
        }
        return std::move(tris_);
    }

private:
    const Vec2d& at(const std::vector<int>& loop, size_t i) const { return pts_[size_t(loop[i])]; }

    double area(const std::vector<int>& loop) const {
        double sum = 0;
        const Vec2d& origin = at(loop, 0);
        for (size_t i = 1; i + 1 < loop.size(); ++i) sum += cross(origin, at(loop, i), at(loop, i + 1));
        return sum;
    }

    size_t rightmost(const std::vector<int>& loop) const {
        size_t best = 0;
        for (size_t i = 1; i < loop.size(); ++i)
            if (at(loop, i).x() > at(loop, best).x()) best = i;
        return best;
    }

    bool contains(const std::vector<int>& loop, const Vec2d& p) const {
        bool inside = false;
        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
            const Vec2d &a = at(loop, i), &b = at(loop, j);
            if ((a.y() > p.y()) != (b.y() > p.y()) &&
                p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x())
                inside = !inside;
        }
        return inside;
    }

    /// Cierto si, desde el vértice i del contorno, p queda hacia el interior.
    bool opensTowards(const std::vector<int>& loop, size_t i, const Vec2d& p) const {
        const size_t n = loop.size();
        const Vec2d &a = at(loop, (i + n - 1) % n), &b = at(loop, i), &c = at(loop, (i + 1) % n);
        if (cross(a, b, c) >= 0) return cross(b, c, p) >= 0 && cross(a, b, p) >= 0;
        return cross(b, c, p) >= 0 || cross(a, b, p) >= 0;
    }

    /// Une un hueco a su contorno con un puente de ida y vuelta.
    void bridge(std::vector<int>& outer, const std::vector<int>& hole) const {
        const size_t n = outer.size(), start = rightmost(hole);
        const Vec2d m = at(hole, start);

        // Primera arista que encuentra un rayo hacia la derecha desde el hueco.
        double hitX = std::numeric_limits<double>::max();
        size_t target = n;
        for (size_t i = 0; i < n; ++i) {
            const size_t j = (i + 1) % n;
            const Vec2d &a = at(outer, i), &b = at(outer, j);
            if ((a.y() > m.y()) == (b.y() > m.y())) continue;
            const double x = a.x() + (m.y() - a.y()) * (b.x() - a.x()) / (b.y() - a.y());
            if (x >= m.x() && x < hitX) {
                hitX = x;
                target = a.x() > b.x() ? i : j;
            }
        }
        if (target < n) {
            // Si algún vértice estorba entre el hueco y el destino, se usa el
            // que forma el menor ángulo con el rayo.
            const Vec2d hit(hitX, m.y()), corner = at(outer, target);
            const double side = corner.y() < m.y() ? -1.0 : 1.0;
            double bestTan = std::numeric_limits<double>::max(), bestDist = bestTan;
            size_t best = n;
            for (size_t i = 0; i < n; ++i) {
                const Vec2d& p = at(outer, i);
                if (p.x() < m.x()) continue;
                const bool isCorner = p == corner;
                if (!isCorner && (side * cross(m, hit, p) < 0 || side * cross(hit, corner, p) < 0 ||
                                  side * cross(corner, m, p) < 0))
                    continue;
                if (!opensTowards(outer, i, m)) continue;
                const double dx = p.x() - m.x(), dy = std::abs(p.y() - m.y());
                const double tangent = dx > 0 ? dy / dx : (dy > 0 ? 1e300 : 0.0), dist = dx * dx + dy * dy;
                if (tangent < bestTan || (tangent == bestTan && dist < bestDist)) {
                    bestTan = tangent;
                    bestDist = dist;
                    best = i;
                }
            }
            if (best < n) target = best;
        } else {
            double bestDist = std::numeric_limits<double>::max();
            for (size_t i = 0; i < n; ++i)
                if (const double d = (at(outer, i) - m).squaredNorm(); d < bestDist) {
                    bestDist = d;
                    target = i;
                }
        }

        std::vector<int> splice;
        splice.reserve(hole.size() + 2);
        for (size_t k = 0; k <= hole.size(); ++k) splice.push_back(hole[(start + k) % hole.size()]);
        splice.push_back(outer[target]);
        outer.insert(outer.begin() + std::ptrdiff_t(target) + 1, splice.begin(), splice.end());
    }

    /// Recorta orejas hasta agotar el contorno: n vértices dan siempre n - 2
    /// triángulos, incluso si alguno acaba teniendo área nula.
    void clipEars(const std::vector<int>& loop) {
        const size_t n = loop.size();
        std::vector<size_t> next(n), prev(n);
        for (size_t i = 0; i < n; ++i) {
            next[i] = (i + 1) % n;
            prev[i] = (i + n - 1) % n;
        }
        auto turn = [&](size_t i) { return cross(at(loop, prev[i]), at(loop, i), at(loop, next[i])); };
        std::vector<char> alive(n, 1), blocking(n);
        std::vector<size_t> blockers;
        for (size_t i = 0; i < n; ++i)
            if ((blocking[i] = turn(i) <= eps_)) blockers.push_back(i);

        auto isEar = [&](size_t i) {
            if (turn(i) <= eps_) return false;
            const Vec2d &a = at(loop, prev[i]), &b = at(loop, i), &c = at(loop, next[i]);
            for (size_t k : blockers) {
                if (!alive[k] || !blocking[k] || k == prev[i] || k == next[i]) continue;
                const Vec2d& p = at(loop, k);
                if (p == a || p == b || p == c) continue;
                if (cross(a, b, p) >= -eps_ && cross(b, c, p) >= -eps_ && cross(c, a, p) >= -eps_)
                    return false;
            }
            return true;
        };

        size_t remaining = n, current = 0, misses = 0;
        while (remaining > 2) {
            size_t ear = current;
            if (remaining > 3 && !isEar(current)) {
                current = next[current];
                if (++misses < remaining) continue;
                // No queda ninguna oreja limpia: se quita el vértice que menos altera la forma.
                double best = std::numeric_limits<double>::max();
                for (size_t k = 0, i = current; k < remaining; ++k, i = next[i])
                    if (const double t = std::abs(turn(i)); t < best) {
                        best = t;
                        ear = i;
                    }
            }
            misses = 0;
            const size_t a = prev[ear], c = next[ear];
            tris_.push_back({loop[a], loop[ear], loop[c]});
            alive[ear] = 0;
            next[a] = c;
            prev[c] = a;
            --remaining;
            for (size_t k : {a, c}) {
                const bool now = turn(k) <= eps_;
                if (now && !blocking[k]) blockers.push_back(k);
                blocking[k] = now;
            }
            if (blockers.size() > 64 && blockers.size() > 2 * remaining)
                std::erase_if(blockers, [&](size_t k) { return !alive[k]; });
            current = next[c];  // Saltar uno reparte los cortes y evita astillas.
        }
    }

    std::span<const Vec2d> pts_;
    const std::vector<std::vector<int>>& loops_;
    std::vector<Triangle> tris_;
    double eps_ = 0;
};

}  // namespace

std::vector<Triangle> triangulateLoops(std::span<const Vec2d> points,
                                       const std::vector<std::vector<int>>& loops) {
    return Triangulator(points, loops).run();
}

std::vector<LoopGroup> groupLoops(std::span<const Vec2d> points, const std::vector<std::vector<int>>& loops) {
    return Triangulator(points, loops).groups();
}

void planeBasis(const Vec3d& normal, Vec3d& u, Vec3d& v) {
    int axis = 0;
    normal.cwiseAbs().minCoeff(&axis);
    u = normal.cross(Vec3d::Unit(axis)).normalized();
    v = normal.cross(u);
}

}  // namespace ff
