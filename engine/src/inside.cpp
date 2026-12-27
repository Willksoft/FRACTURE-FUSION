#include "ff/inside.h"

#include <algorithm>
#include <cmath>

namespace ff {

InsideTester::InsideTester(TriMesh mesh) : mesh_(std::move(mesh)) {
    Vec2d lo = Vec2d::Constant(std::numeric_limits<double>::max()), hi = -lo;
    for (const Vec3d& p : mesh_.points) {
        lo = lo.cwiseMin(p.head<2>());
        hi = hi.cwiseMax(p.head<2>());
    }
    if (mesh_.points.empty()) lo = hi = Vec2d::Zero();
    resolution_ = std::clamp<size_t>(size_t(std::sqrt(double(mesh_.tris.size()))), 1, 1024);
    origin_ = lo;
    cell_ = ((hi - lo) / double(resolution_)).cwiseMax(1e-300);

    // Dos pasadas: contar cuántos triángulos toca cada celda y después repartirlos.
    const auto forEachCell = [&](const Triangle& t, auto&& visit) {
        const Vec3d &a = mesh_.points[size_t(t[0])], &b = mesh_.points[size_t(t[1])], &c = mesh_.points[size_t(t[2])];
        const Vec3d low = a.cwiseMin(b).cwiseMin(c), high = a.cwiseMax(b).cwiseMax(c);
        for (size_t y = column(low.y(), 1); y <= column(high.y(), 1); ++y)
            for (size_t x = column(low.x(), 0); x <= column(high.x(), 0); ++x) visit(y * resolution_ + x);
    };
    cellStart_.assign(resolution_ * resolution_ + 1, 0);
    for (const auto& t : mesh_.tris) forEachCell(t, [&](size_t c) { ++cellStart_[c + 1]; });
    for (size_t i = 1; i < cellStart_.size(); ++i) cellStart_[i] += cellStart_[i - 1];
    cellTris_.resize(size_t(cellStart_.back()));
    std::vector<int> next(cellStart_.begin(), cellStart_.end() - 1);
    for (size_t i = 0; i < mesh_.tris.size(); ++i)
        forEachCell(mesh_.tris[i], [&](size_t c) { cellTris_[size_t(next[c]++)] = int(i); });
}

size_t InsideTester::column(double value, int axis) const {
    const double index = std::floor((value - origin_[axis]) / cell_[axis]);
    return size_t(std::clamp(index, 0.0, double(resolution_ - 1)));
}

bool InsideTester::contains(const Vec3d& p) const {
    // Se cuentan las vueltas de la superficie alrededor de una semirrecta hacia
    // +Z: +1 al salir por una cara y -1 al entrar.
    const size_t cell = column(p.y(), 1) * resolution_ + column(p.x(), 0);
    int winding = 0;
    for (int k = cellStart_[cell]; k < cellStart_[cell + 1]; ++k) {
        const Triangle& t = mesh_.tris[size_t(cellTris_[size_t(k)])];
        // Cada arista se evalúa siempre en el mismo sentido y con intervalos
        // semiabiertos, así dos triángulos vecinos nunca cuentan ambos, ni
        // ninguno, un punto que cae sobre la arista que comparten.
        bool covered = false;
        for (size_t e = 0; e < 3; ++e) {
            const int i = std::min(t[e], t[(e + 1) % 3]), j = std::max(t[e], t[(e + 1) % 3]);
            const Vec3d &a = mesh_.points[size_t(i)], &b = mesh_.points[size_t(j)];
            if ((a.y() > p.y()) != (b.y() > p.y()) &&
                p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x())
                covered = !covered;
        }
        if (!covered) continue;
        const Vec3d &a = mesh_.points[size_t(t[0])], &b = mesh_.points[size_t(t[1])], &c = mesh_.points[size_t(t[2])];
        const Vec3d normal = (b - a).cross(c - a);
        if (normal.z() == 0) continue;
        const double z = a.z() - (normal.x() * (p.x() - a.x()) + normal.y() * (p.y() - a.y())) / normal.z();
        if (z > p.z()) winding += normal.z() > 0 ? 1 : -1;
    }
    return winding != 0;
}

}  // namespace ff
