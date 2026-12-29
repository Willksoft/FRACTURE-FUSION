#include "light_cache.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <bit>
#include <cmath>

namespace ff {
namespace {

constexpr float kFixed = 65536;
constexpr float kEnough = 12;  ///< Muestras que hacen falta para fiarse de un trozo.

size_t scatter(uint64_t x) {
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return size_t(x ^ (x >> 31));
}

/// Veces que hay que doblar 1 para llegar a `v`.
int levelOf(float v) { return std::clamp(int((std::bit_cast<uint32_t>(v) + 0x7fffff) >> 23) - 127, 0, 31); }

}  // namespace

LightCache::LightCache(const Vec3& eye, float smallest) : cells_(kCells), eye_(eye), smallest_(smallest) {}

float LightCache::sizeAt(const Vec3& p) const {
    // Se duplica cada vez que se dobla la distancia: la cámara se puede mover sin que cambien todos.
    const float wanted = std::max((p - eye_).norm() * 0.018f, smallest_);
    return std::ldexp(smallest_, levelOf(wanted / smallest_));
}

uint64_t LightCache::keyOf(const Vec3& p, const Vec3& n) const {
    const auto level = uint64_t(levelOf(std::max((p - eye_).norm() * 0.018f / smallest_, 1.f)));
    const float size = std::ldexp(smallest_, int(level));
    // Un poco hacia fuera: así una superficie que coincide con el borde de los dados cae siempre en el mismo.
    const Vec3 q = (p + n * (size * 0.25f)) / size;
    const auto part = [](float v) { return uint64_t(int64_t(std::floor(std::clamp(v, -250000.f, 250000.f))) + 262144) & 0x7ffff; };
    int axis;
    n.cwiseAbs().maxCoeff(&axis);
    const uint64_t side = uint64_t(axis) * 2 + (n[axis] < 0);
    // 19 bits por eje no dejan sitio para todo: el tamaño y el lado se mezclan aparte.
    const uint64_t place = part(q.x()) | part(q.y()) << 19 | part(q.z()) << 38;
    return (place ^ (level * 8 + side + 1) * 0x9e3779b97f4a7c15ull) | 1;
}

bool LightCache::find(const Vec3& p, const Vec3& normal, Vec3& light) const {
    const uint64_t key = keyOf(p, normal);
    for (size_t i = scatter(key), n = 0; n < kTries; ++i, ++n) {
        const Cell& c = cells_[i & (kCells - 1)];
        const uint64_t k = c.key.load(std::memory_order_relaxed);
        if (k == 0) return false;
        if (k != key) continue;
        if (c.samples < kEnough) return false;
        light = Vec3(c.light[0], c.light[1], c.light[2]);
        return true;
    }
    return false;
}

void LightCache::add(const Vec3& p, const Vec3& normal, const Vec3& light) {
    if (!light.allFinite()) return;
    const uint64_t key = keyOf(p, normal);
    for (size_t i = scatter(key), n = 0; n < kTries; ++i, ++n) {
        Cell& c = cells_[i & (kCells - 1)];
        uint64_t k = c.key.load(std::memory_order_relaxed);
        if (k == 0 && c.key.compare_exchange_strong(k, key, std::memory_order_relaxed)) k = key;
        if (k != key) continue;
        for (int j = 0; j < 3; ++j) c.sum[j].fetch_add(int64_t(std::clamp(light[j], 0.f, 64.f) * kFixed), std::memory_order_relaxed);
        c.count.fetch_add(1, std::memory_order_relaxed);
        return;
    }
}

void LightCache::refresh(float remembered) {
    std::atomic<size_t> used{0};
    tbb::parallel_for(tbb::blocked_range<size_t>(0, kCells, 8192), [&](const tbb::blocked_range<size_t>& range) {
        size_t here = 0;
        for (size_t i = range.begin(); i < range.end(); ++i) {
            Cell& c = cells_[i];
            if (c.key.load(std::memory_order_relaxed) == 0) continue;
            ++here;
            const auto count = float(c.count.exchange(0, std::memory_order_relaxed));
            if (count == 0) {
                ++c.age;
                continue;
            }
            c.age = 0;
            const float before = std::min(c.samples, std::max(remembered - count, 0.f)), total = before + count;
            for (int j = 0; j < 3; ++j) c.light[j] = (c.light[j] * before + float(double(c.sum[j].exchange(0, std::memory_order_relaxed)) / double(kFixed))) / total;
            c.samples = total;
        }
        used += here;
    });
    if (used < kCells * 6 / 10) return;
    // Casi lleno: se quedan los que se han usado hace poco.
    std::vector<Cell> old(kCells);
    old.swap(cells_);
    size_t kept = 0;
    for (int oldest : {24, 6, 1}) {
        kept = size_t(std::count_if(old.begin(), old.end(), [&](const Cell& c) { return c.key.load() != 0 && c.age < oldest; }));
        if (kept >= kCells * 4 / 10) continue;
        for (const Cell& c : old) {
            const uint64_t key = c.key.load();
            if (key == 0 || c.age >= oldest) continue;
            for (size_t i = scatter(key), n = 0; n < kTries; ++i, ++n) {
                Cell& to = cells_[i & (kCells - 1)];
                if (to.key.load() != 0) continue;
                to.key = key;
                std::copy(c.light, c.light + 3, to.light);
                to.samples = c.samples;
                to.age = c.age;
                break;
            }
        }
        return;
    }
}

void LightCache::clear() { std::vector<Cell>(kCells).swap(cells_); }

}  // namespace ff
