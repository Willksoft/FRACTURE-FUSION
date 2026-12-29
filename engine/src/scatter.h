#pragma once

#include "ff/mesh_ops.h"

#include <stop_token>

namespace ff {

/// Puntos repartidos al azar dentro de una malla cerrada. Lanza CookError si la
/// malla está abierta o no encierra volumen.
std::vector<Vec3> scatterInVolume(const TriMesh& mesh, int count, uint64_t seed, std::stop_token stop);

/// Puntos repartidos por la superficie en proporción al área y, si se da, a la
/// densidad de cada punto de la malla.
std::vector<Vec3> scatterOnSurface(const TriMesh& mesh, int count, uint64_t seed, const std::vector<float>& density = {});

}  // namespace ff
