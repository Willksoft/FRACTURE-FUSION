#include "noise.h"

#include "hash.h"

#include <cmath>

namespace ff {
namespace {

double gradient(int64_t x, int64_t y, int64_t z, uint64_t seed, const Vec3d& d) {
    const uint64_t h = mix64(uint64_t(x) * 0x8da6b343ull ^ mix64(uint64_t(y) * 0xd8163841ull ^
                             mix64(uint64_t(z) * 0xcb1ab31full ^ seed)));
    // Las doce direcciones de Perlin: hacia el centro de cada arista de un cubo.
    switch (h % 12) {
        case 0: return d.x() + d.y();
        case 1: return -d.x() + d.y();
        case 2: return d.x() - d.y();
        case 3: return -d.x() - d.y();
        case 4: return d.x() + d.z();
        case 5: return -d.x() + d.z();
        case 6: return d.x() - d.z();
        case 7: return -d.x() - d.z();
        case 8: return d.y() + d.z();
        case 9: return -d.y() + d.z();
        case 10: return d.y() - d.z();
        default: return -d.y() - d.z();
    }
}

double fade(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }

double perlin(const Vec3d& p, uint64_t seed) {
    const Vec3d base(std::floor(p.x()), std::floor(p.y()), std::floor(p.z()));
    const Vec3d f = p - base;
    const auto x = int64_t(base.x()), y = int64_t(base.y()), z = int64_t(base.z());
    const double u = fade(f.x()), v = fade(f.y()), w = fade(f.z());
    const auto corner = [&](int dx, int dy, int dz) {
        return gradient(x + dx, y + dy, z + dz, seed, f - Vec3d(dx, dy, dz));
    };
    const auto lerp = [](double a, double b, double t) { return a + (b - a) * t; };
    return lerp(lerp(lerp(corner(0, 0, 0), corner(1, 0, 0), u), lerp(corner(0, 1, 0), corner(1, 1, 0), u), v),
                lerp(lerp(corner(0, 0, 1), corner(1, 0, 1), u), lerp(corner(0, 1, 1), corner(1, 1, 1), u), v), w);
}

}  // namespace

double fractalNoise(const Vec3d& p, int octaves, uint64_t seed) {
    double sum = 0, amplitude = 1, total = 0, frequency = 1;
    for (int i = 0; i < octaves; ++i) {
        sum += amplitude * perlin(p * frequency, mix64(seed + uint64_t(i)));
        total += amplitude;
        amplitude *= 0.5;
        frequency *= 2;
    }
    return total > 0 ? sum / total : 0;
}

}  // namespace ff
