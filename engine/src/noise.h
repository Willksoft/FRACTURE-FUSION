#pragma once

#include "ff/math.h"

#include <cstdint>

namespace ff {

/// Ruido de Perlin con varias octavas, aproximadamente en [-1, 1].
double fractalNoise(const Vec3d& p, int octaves, uint64_t seed);

}  // namespace ff
