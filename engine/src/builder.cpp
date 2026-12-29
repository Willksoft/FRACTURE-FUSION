#include "builder.h"

namespace ff {

void Builder::tube(const std::vector<Vec3>& through, float radius, const Material& m, float meters, int sides) {
    std::vector<Vec3> path;
    const size_t n = through.size();
    for (size_t i = 0; i + 1 < n; ++i) {
        const Vec3 a = through[i > 0 ? i - 1 : 0], b = through[i], c = through[i + 1], d = through[std::min(i + 2, n - 1)];
        const int steps = n == 2 ? 1 : 8;
        for (int s = 0; s < steps; ++s) {
            const float t = float(s) / float(steps), t2 = t * t, t3 = t2 * t;
            path.push_back(0.5f * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (3 * b - a - 3 * c + d) * t3));
        }
    }
    path.push_back(through.back());
    std::vector<Vec3> points;
    std::vector<int32_t> starts{0}, vertices;
    Vec3 side = Vec3::Zero();
    for (size_t i = 0; i < path.size(); ++i) {
        const Vec3 way = (path[std::min(i + 1, path.size() - 1)] - path[i > 0 ? i - 1 : 0]).normalized();
        // El lado se arrastra de un anillo al siguiente para que el tubo no se retuerza.
        side -= way * side.dot(way);
        if (side.norm() < 1e-4f) side = way.unitOrthogonal();
        side.normalize();
        const Vec3 up = way.cross(side);
        for (int s = 0; s < sides; ++s) {
            const float a = 2 * float(kPi) * float(s) / float(sides);
            points.push_back(path[i] + radius * (side * std::cos(a) + up * std::sin(a)));
        }
    }
    const auto at = [&](size_t ring, int s) { return int32_t(ring) * sides + s % sides; };
    for (size_t r = 0; r + 1 < path.size(); ++r)
        for (int s = 0; s < sides; ++s) {
            for (int32_t v : {at(r, s), at(r, s + 1), at(r + 1, s + 1), at(r + 1, s)}) vertices.push_back(v);
            starts.push_back(int32_t(vertices.size()));
        }
    for (int s = sides; s-- > 0;) vertices.push_back(at(0, s));
    starts.push_back(int32_t(vertices.size()));
    for (int s = 0; s < sides; ++s) vertices.push_back(at(path.size() - 1, s));
    starts.push_back(int32_t(vertices.size()));
    add(Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices)), m, meters);
}

}  // namespace ff
