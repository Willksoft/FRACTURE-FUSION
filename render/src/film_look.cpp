#include "film_look.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>

namespace ff {
namespace {

struct Plane {
    int width, height;
    std::vector<Vec3> color;
    const Vec3& at(int x, int y) const { return color[size_t(std::clamp(y, 0, height - 1)) * size_t(width) + size_t(std::clamp(x, 0, width - 1))]; }
};

/// La mitad de grande, con un filtro de 4x4 que no deja cuadros.
Plane smaller(const Plane& from) {
    Plane to{std::max(from.width / 2, 1), std::max(from.height / 2, 1), {}};
    to.color.resize(size_t(to.width) * size_t(to.height));
    constexpr float kWeights[4] = {0.125f, 0.375f, 0.375f, 0.125f};
    tbb::parallel_for(0, to.height, [&](int y) {
        for (int x = 0; x < to.width; ++x) {
            Vec3 sum = Vec3::Zero();
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) sum += from.at(2 * x + i - 1, 2 * y + j - 1) * (kWeights[i] * kWeights[j]);
            to.color[size_t(y) * size_t(to.width) + size_t(x)] = sum;
        }
    });
    return to;
}

/// Suma `small`, estirada al tamaño de `to`.
void addStretched(std::vector<Vec3>& to, int width, int height, const Plane& small, float keep, float amount) {
    tbb::parallel_for(0, height, [&](int y) {
        const float v = (float(y) + 0.5f) * float(small.height) / float(height) - 0.5f, b = v - std::floor(v);
        const int y0 = int(std::floor(v));
        for (int x = 0; x < width; ++x) {
            const float u = (float(x) + 0.5f) * float(small.width) / float(width) - 0.5f, a = u - std::floor(u);
            const int x0 = int(std::floor(u));
            const Vec3 c = (small.at(x0, y0) * (1 - a) + small.at(x0 + 1, y0) * a) * (1 - b) + (small.at(x0, y0 + 1) * (1 - a) + small.at(x0 + 1, y0 + 1) * a) * b;
            Vec3& out = to[size_t(y) * size_t(width) + size_t(x)];
            out = out * keep + c * amount;
        }
    });
}

}  // namespace

Vec3 onScreen(const Vec3& light) {
    const auto one = [](float v) { return v <= 0.0031308f ? 12.92f * std::max(v, 0.f) : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; };
    return {one(light.x()), one(light.y()), one(light.z())};
}

Vec3 filmTone(const Vec3& light) {
    // Los tres colores se acercan un poco antes de la curva y se separan después: un rojo
    // muy fuerte acaba en rosa y en blanco, no en un rojo plano.
    constexpr float kBlend = 0.13f, kGray = 0.44f, kSlope = 1.28f;
    const Vec3 c = light.cwiseMax(0.f).cwiseMin(1e6f);
    const Vec3 mixed = c * (1 - kBlend) + Vec3::Constant(c.mean() * kBlend);
    Vec3 out;
    for (int k = 0; k < 3; ++k) {
        const float v = std::pow(mixed[k] / kGray, kSlope);
        out[k] = v / (v + 1);
    }
    // No se deshace del todo: la película también quita algo de color a las luces.
    constexpr float kBack = 0.15f;
    const float mean = out.mean();
    out = out * (1 + kBack) - Vec3::Constant(mean * kBack);
    return out.cwiseMax(0.f).cwiseMin(1.f);
}

void glow(std::vector<Vec3>& light, int width, int height, float amount) {
    if (!(amount > 0) || width < 16 || height < 16) return;
    std::vector<Plane> levels;
    Plane first{width, height, light};
    // Un punto suelto muchísimo más brillante no debe encender toda la imagen.
    for (Vec3& c : first.color) c = c.cwiseMin(40.f);
    levels.push_back(smaller(first));
    first.color.clear();
    while (std::min(levels.back().width, levels.back().height) > 8 && levels.size() < 7) levels.push_back(smaller(levels.back()));
    for (size_t i = levels.size() - 1; i > 0; --i) addStretched(levels[i - 1].color, levels[i - 1].width, levels[i - 1].height, levels[i], 0.45f, 0.55f);
    addStretched(light, width, height, levels.front(), 1 - amount, amount);
}

float cornerFall(int x, int y, int width, int height, float amount) {
    const float u = (2 * float(x) + 1) / float(width) - 1, v = (2 * float(y) + 1) / float(height) - 1;
    // La caída natural de una lente: el coseno del ángulo a la cuarta.
    const float t = 1 + (u * u + v * v) / 2 * amount;
    return 1 / (t * t);
}

}  // namespace ff
