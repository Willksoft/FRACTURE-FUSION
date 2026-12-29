#include "surfaces.h"

#include "ff/image.h"
#include "ff/texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <mutex>

namespace ff::surfaces {
namespace {

constexpr int kSize = 1024;

/// Número entre 0 y 1 que solo depende de sus datos.
float chance(int x, int y, int seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xffffff) / float(0xffffff);
}

int wrap(int v, int n) { return ((v % n) + n) % n; }

/// Ruido suave que se repite cada `cells` celdas, para que la imagen no tenga costuras.
float smoothNoise(float x, float y, int cellsX, int cellsY, int seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * (3 - 2 * tx), ty = ty * ty * (3 - 2 * ty);
    const auto at = [&](int i, int j) { return chance(wrap(int(fx) + i, cellsX), wrap(int(fy) + j, cellsY), seed); };
    return (at(0, 0) * (1 - tx) + at(1, 0) * tx) * (1 - ty) + (at(0, 1) * (1 - tx) + at(1, 1) * tx) * ty;
}

float clouds(float u, float v, int cellsX, int cellsY, int octaves, int seed) {
    float sum = 0, amount = 0.5f, total = 0;
    for (int o = 0; o < octaves; ++o) {
        sum += amount * smoothNoise(u * float(cellsX), v * float(cellsY), cellsX, cellsY, seed + o);
        total += amount;
        amount *= 0.5f, cellsX *= 2, cellsY *= 2;
    }
    return sum / total;
}

struct Texel {
    float shade = 1;   ///< Multiplica al color.
    float rough = 0.6f;
    float height = 0.5f;
};

Texel grain(float u, float v, int seed) {
    // Vetas largas que se tuercen un poco.
    const float bend = clouds(u, v, 2, 6, 3, seed);
    const float rings = 0.5f + 0.5f * std::sin(2 * float(kPi) * (v * 9 + bend * 3.2f));
    const float fibre = clouds(u, v, 8, 256, 2, seed + 7);
    const float shade = 0.70f + 0.20f * rings + 0.22f * (fibre - 0.5f) + 0.16f * (bend - 0.5f);
    return {shade, 0.42f + 0.22f * (1 - rings) + 0.1f * fibre, 0.45f + 0.25f * (fibre - 0.5f) + 0.1f * rings};
}

Texel texel(Kind kind, float u, float v) {
    switch (kind) {
        case Kind::Wood: return grain(u, v, 3);
        case Kind::Planks: {
            // Ocho tablas a lo ancho, cada una con dos juntas a distinta altura.
            const int board = std::min(7, int(v * 8));
            const float inside = v * 8 - float(board), shift = chance(board, 0, 11);
            const float along = u * 2 + shift;
            const int length = wrap(int(std::floor(along)), 2);
            const float end = along - std::floor(along);
            const int id = board * 2 + length;
            Texel t = grain(std::fmod(u + chance(id, 1, 5), 1.f), std::fmod(inside / 8 + chance(id, 2, 5), 1.f), 3);
            t.shade *= 0.82f + 0.34f * chance(id, 3, 5);
            const float gap = std::min({inside, 1 - inside, end * 6, (1 - end) * 6});
            const float seam = std::clamp(gap / 0.03f, 0.f, 1.f);
            t.shade *= 0.35f + 0.65f * seam;
            t.height = t.height * 0.35f + 0.6f * seam;
            t.rough = t.rough * 0.8f + (1 - seam) * 0.4f;
            return t;
        }
        case Kind::Fabric: {
            const float x = u * 160, y = v * 160;
            const bool over = (int(x) + int(y)) % 2 == 0;
            const float a = std::sin(float(kPi) * (x - std::floor(x))), b = std::sin(float(kPi) * (y - std::floor(y)));
            const float thread = over ? a : b, lint = clouds(u, v, 90, 90, 2, 21);
            return {0.72f + 0.26f * thread + 0.18f * (lint - 0.5f), 0.92f, 0.2f + 0.6f * thread};
        }
        case Kind::Leather: {
            const float a = clouds(u, v, 60, 60, 3, 31), crease = std::abs(clouds(u, v, 26, 26, 3, 37) - 0.5f) * 2;
            const float wear = clouds(u, v, 3, 3, 3, 39);
            return {0.86f + 0.2f * (wear - 0.5f) + 0.1f * a, 0.38f + 0.25f * wear, 0.35f * a + 0.5f * std::min(1.f, crease * 3)};
        }
        case Kind::Plaster: {
            const float roller = clouds(u, v, 90, 90, 3, 41), stain = clouds(u, v, 2, 2, 4, 43);
            return {0.97f + 0.05f * (stain - 0.5f), 0.88f, 0.3f + 0.4f * roller};
        }
        case Kind::Tiles: {
            const float x = u * 4, y = v * 4;
            const int id = int(x) * 4 + int(y);
            const float fx = x - std::floor(x), fy = y - std::floor(y);
            const float seam = std::clamp((std::min({fx, 1 - fx, fy, 1 - fy}) - 0.008f) / 0.012f, 0.f, 1.f);
            const float marble = clouds(u, v, 6, 6, 5, 47 + id % 5);
            const float vein = std::pow(1 - std::abs(2 * marble - 1), 9.f);
            return {(0.95f + 0.07f * (chance(id, 0, 49) - 0.5f) - 0.13f * vein) * (0.55f + 0.45f * seam), 0.16f + 0.7f * (1 - seam) + 0.08f * marble, 0.2f + 0.6f * seam};
        }
        case Kind::Concrete: {
            const float big = clouds(u, v, 3, 3, 5, 53), fine = clouds(u, v, 120, 120, 2, 57);
            const float hole = std::clamp((chance(int(u * 220), int(v * 220), 59) - 0.994f) * 160, 0.f, 1.f);
            return {0.88f + 0.28f * (big - 0.5f) + 0.1f * (fine - 0.5f) - 0.3f * hole, 0.86f, 0.55f + 0.2f * fine - 0.4f * hole};
        }
        case Kind::Carpet: {
            const float tuft = clouds(u, v, 170, 170, 2, 61), wear = clouds(u, v, 4, 4, 3, 67);
            return {0.6f + 0.55f * tuft + 0.15f * (wear - 0.5f), 1, tuft};
        }
        case Kind::Metal: {
            const float scratch = clouds(u, v, 4, 400, 2, 71);
            return {0.92f + 0.12f * (scratch - 0.5f), 0.28f + 0.2f * scratch, 0.5f + 0.2f * (scratch - 0.5f)};
        }
        case Kind::Paint: {
            const float orange = clouds(u, v, 70, 70, 2, 73), wear = clouds(u, v, 3, 3, 3, 79);
            return {0.98f + 0.04f * (wear - 0.5f), 0.4f + 0.12f * wear, 0.45f + 0.15f * orange};
        }
    }
    return {};
}

struct Images {
    int32_t color = 0, rough = 0, bump = 0;
};

const Images& imagesOf(Kind kind) {
    static std::array<Images, 10> all;
    static std::array<std::once_flag, 10> done;
    const auto k = size_t(kind);
    std::call_once(done[k], [&] {
        Image color{kSize, kSize, std::vector<uint8_t>(size_t(kSize) * kSize * 4)}, rough = color, bump = color;
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                const Texel t = texel(kind, (float(x) + 0.5f) / kSize, (float(y) + 0.5f) / kSize);
                const auto put = [&](Image& image, float v) {
                    uint8_t* p = &image.rgba[size_t(4 * (y * kSize + x))];
                    p[0] = p[1] = p[2] = uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255));
                    p[3] = 255;
                };
                put(color, t.shade), put(rough, t.rough), put(bump, t.height);
            }
        const std::string name = "superficie " + std::to_string(k);
        all[k] = {textures::add(encodePng(color), name + " color"), textures::add(encodePng(rough), name + " rugosidad"), textures::add(encodePng(bump), name + " relieve")};
    });
    return all[k];
}

}  // namespace

float metersOf(Kind kind) {
    switch (kind) {
        case Kind::Planks: return 1.6f;
        case Kind::Wood: return 1.2f;
        case Kind::Fabric: return 0.35f;
        case Kind::Leather: return 0.6f;
        case Kind::Plaster: return 1.0f;
        case Kind::Tiles: return 2.4f;
        case Kind::Concrete: return 2.5f;
        case Kind::Carpet: return 1.0f;
        case Kind::Metal: return 0.6f;
        case Kind::Paint: return 1.0f;
    }
    return 1;
}

Material make(Kind kind, const Vec3& color) {
    const Images& images = imagesOf(kind);
    Material m;
    m.color = color;
    m.roughness = 1;
    m.texture = images.color, m.roughTexture = images.rough, m.bumpTexture = images.bump;
    m.metal = kind == Kind::Metal ? 1.f : 0.f;
    switch (kind) {
        case Kind::Planks: m.bump = 0.0015f; break;
        case Kind::Fabric: m.bump = 0.0006f; break;
        case Kind::Leather: m.bump = 0.0006f; break;
        case Kind::Plaster: m.bump = 0.0006f; break;
        case Kind::Tiles: m.bump = 0.0015f; break;
        case Kind::Concrete: m.bump = 0.002f; break;
        case Kind::Carpet: m.bump = 0.006f; break;
        default: m.bump = 0.0003f;
    }
    return m;
}

}  // namespace ff::surfaces
