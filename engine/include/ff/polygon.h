#pragma once

#include "ff/math.h"

#include <array>
#include <span>
#include <vector>

namespace ff {

using Triangle = std::array<int, 3>;

/// Triangula una región plana definida por lazos cerrados de índices a `points`.
/// Los lazos antihorarios son contornos y los horarios, huecos.
///
/// Usa todos los vértices de todos los lazos, aunque sean colineales o
/// coincidan. Si se saltara alguno, la tapa no encajaría con la malla que
/// cierra y quedaría una rendija.
std::vector<Triangle> triangulateLoops(std::span<const Vec2d> points,
                                       const std::vector<std::vector<int>>& loops);

/// Un contorno y los huecos que contiene, como índices a la lista de lazos.
struct LoopGroup {
    size_t outer;
    std::vector<size_t> holes;
};

/// Reparte los lazos en regiones independientes. Un hueco sin contorno que lo
/// rodee, cosa que solo ocurre por redondeo, forma su propia región.
std::vector<LoopGroup> groupLoops(std::span<const Vec2d> points, const std::vector<std::vector<int>>& loops);

/// Base (u, v) perpendicular a `normal`, con u × v = normal.
void planeBasis(const Vec3d& normal, Vec3d& u, Vec3d& v);

}  // namespace ff
