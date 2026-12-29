#include "scatter.h"

#include "ff/inside.h"
#include "ff/node_type.h"
#include "parallel.h"
#include "random.h"

#include <algorithm>
#include <cmath>

namespace ff {

std::vector<Vec3> scatterInVolume(const TriMesh& mesh, int count, uint64_t seed, std::stop_token stop) {
    if (!isClosed(mesh.tris)) throw CookError("La malla está abierta y no tiene interior");
    Vec3d lo = mesh.points[size_t(mesh.tris[0][0])], hi = lo;
    for (const auto& t : mesh.tris)
        for (int v : t) {
            lo = lo.cwiseMin(mesh.points[size_t(v)]);
            hi = hi.cwiseMax(mesh.points[size_t(v)]);
        }
    const Vec3d size = hi - lo;
    // Se prueban puntos de la caja que envuelve la malla hasta dar con uno interior.
    const double share = std::abs(signedVolume(mesh.points, mesh.tris)) / size.prod();
    if (!(share > 1e-5)) throw CookError("La malla no encierra ningún volumen");
    const int maxTries = int(std::min(60.0 / share, 2e6));

    const InsideTester inside(mesh);
    std::vector<Vec3> points(static_cast<size_t>(count));
    parallelFor(points.size(), 16, [&](size_t i) {
        if (stop.stop_requested()) throw Cancelled{};
        Random random(seed, i);
        for (int attempt = 0; attempt < maxTries; ++attempt) {
            Vec3d p;
            for (int k = 0; k < 3; ++k) p[k] = lo[k] + size[k] * random.unit();
            if (inside.contains(p)) {
                points[i] = p.cast<float>();
                return;
            }
        }
        throw CookError("No se han encontrado puntos dentro de la malla");
    });
    return points;
}

std::vector<Vec3> scatterOnSurface(const TriMesh& mesh, int count, uint64_t seed, const std::vector<float>& density) {
    std::vector<double> cumulative;
    cumulative.reserve(mesh.tris.size());
    double total = 0;
    const auto densities = [&](const Triangle& t) { return Vec3d(density[size_t(t[0])], density[size_t(t[1])], density[size_t(t[2])]); };
    for (const auto& t : mesh.tris) {
        const Vec3d &a = mesh.points[size_t(t[0])], &b = mesh.points[size_t(t[1])], &c = mesh.points[size_t(t[2])];
        cumulative.push_back(total += (b - a).cross(c - a).norm() * (density.empty() ? 1 : densities(t).mean()));
    }
    if (!(total > 0)) throw CookError(density.empty() ? "La malla no tiene superficie" : "No hay nada pintado en la máscara");

    std::vector<Vec3> points(static_cast<size_t>(count));
    parallelFor(points.size(), 1024, [&](size_t i) {
        Random random(seed, i);
        const auto it = std::upper_bound(cumulative.begin(), cumulative.end(), random.unit() * total);
        const auto& t = mesh.tris[std::min(size_t(it - cumulative.begin()), mesh.tris.size() - 1)];
        double r = std::sqrt(random.unit()), s = random.unit();
        if (!density.empty()) {
            // Dentro del triángulo, más puntos hacia las esquinas más densas.
            const Vec3d d = densities(t);
            for (int tries = 0; tries < 64; ++tries) {
                if (random.unit() * d.maxCoeff() <= d[0] * (1 - r) + d[1] * (r * (1 - s)) + d[2] * (r * s)) break;
                r = std::sqrt(random.unit()), s = random.unit();
            }
        }
        points[i] = (mesh.points[size_t(t[0])] * (1 - r) + mesh.points[size_t(t[1])] * (r * (1 - s)) +
                     mesh.points[size_t(t[2])] * (r * s)).cast<float>();
    });
    return points;
}

}  // namespace ff
