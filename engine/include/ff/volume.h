#pragma once

#include "ff/math.h"

#include <array>
#include <cstdint>
#include <vector>

namespace ff {

/// Humo o fuego en una rejilla de cubos. Los valores se guardan comprimidos,
/// porque una animación guarda un volumen por fotograma.
struct Volume {
    std::array<int, 3> size{0, 0, 0};
    Vec3 origin = Vec3::Zero();  ///< Esquina mínima.
    float voxel = 0.1f;          ///< Lado de cada cubo, en metros.
    std::vector<uint16_t> density;  ///< X varía más rápido, luego Y y luego Z.
    std::vector<uint8_t> heat;      ///< De 0 (frío) a 255 (lo más caliente).
    float densityScale = 1;         ///< Densidad que representa el valor 65535.
    float opacity = 8;              ///< Luz que quita un metro de densidad 1.
    Vec3 color = Vec3::Constant(0.75f);

    size_t index(int x, int y, int z) const { return size_t(x) + size_t(size[0]) * (size_t(y) + size_t(size[1]) * size_t(z)); }
    float densityAt(int x, int y, int z) const { return float(density[index(x, y, z)]) / 65535 * densityScale; }
    float heatAt(int x, int y, int z) const { return float(heat[index(x, y, z)]) / 255; }
    Vec3 extent() const { return Vec3(float(size[0]), float(size[1]), float(size[2])) * voxel; }
    size_t byteSize() const { return density.size() * 2 + heat.size() + sizeof(Volume); }
};

}  // namespace ff
