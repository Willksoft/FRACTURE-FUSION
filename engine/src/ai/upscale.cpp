// Agranda imágenes con Real-ESRGAN.
#include "ai/net.h"
#include "ff/ai.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ff {

Picture upscaled(const Picture& in, int times, std::stop_token stop) {
    if (times != 2 && times != 4) throw std::runtime_error("Solo se puede ampliar 2 o 4 veces");
    const auto net = ai::Net::shared("ampliar");
    constexpr int kTile = 128, kMargin = 20, kNet = 4;  // cada punto depende de los 18 de alrededor: las juntas no se notan
    const int part = kNet / times;
    Picture out(in.width * times, in.height * times);
    const auto source = [&](int x, int y) -> const Vec4& { return in.at(std::clamp(x, 0, in.width - 1), std::clamp(y, 0, in.height - 1)); };
    // El modelo no conoce luces más fuertes que el blanco: se le quitan y se devuelven después.
    const auto peakOf = [&](int x, int y) {
        const Vec4& v = source(x, y);
        return std::max(1.f, v.head<3>().maxCoeff() / std::max(v.w(), 1e-6f));
    };
    /// El color sin la opacidad ni las luces fuertes, de 0 a 1.
    const auto plain = [&](int x, int y) -> Vec3 {
        const Vec4& v = source(x, y);
        return (v.head<3>() / (std::max(v.w(), 1e-6f) * peakOf(x, y))).cwiseMax(0.f).cwiseMin(1.f);
    };
    for (int ty = 0; ty < in.height; ty += kTile)
        for (int tx = 0; tx < in.width; tx += kTile) {
            const int w = std::min(kTile, in.width - tx), h = std::min(kTile, in.height - ty);
            ai::Tensor tile(3, h + 2 * kMargin, w + 2 * kMargin);
            for (int y = 0; y < tile.height; ++y)
                for (int x = 0; x < tile.width; ++x) {
                    const Vec3 seen = plain(tx + x - kMargin, ty + y - kMargin).array().pow(1 / 2.2f);
                    for (int k = 0; k < 3; ++k) tile.plane(k)[size_t(y) * size_t(tile.width) + size_t(x)] = seen[k];
                }
            const ai::Tensor big = net->run(std::move(tile), stop);
            /// Media de un cuadro de puntos del resultado, contados desde la esquina del trozo.
            const auto mean = [&](int x, int y, int side) -> Vec3 {
                Vec3 sum = Vec3::Zero();
                for (int j = 0; j < side; ++j)
                    for (int i = 0; i < side; ++i) {
                        const size_t at = size_t(kMargin * kNet + y + j) * size_t(big.width) + size_t(kMargin * kNet + x + i);
                        for (int k = 0; k < 3; ++k) sum[k] += std::pow(std::clamp(big.plane(k)[at], 0.f, 1.f), 2.2f);
                    }
                return sum / float(side * side);
            };
            // Lo que el modelo desvía el color de cada punto, para devolverlo a su sitio.
            std::vector<Vec3> drift(size_t(w + 2) * size_t(h + 2));
            parallelFor(size_t(h + 2), 4, [&](size_t row) {
                const int y = int(row) - 1;
                for (int x = -1; x <= w; ++x) drift[row * size_t(w + 2) + size_t(x + 1)] = plain(tx + x, ty + y) - mean(x * kNet, y * kNet, kNet);
            });
            parallelFor(size_t(h * times), 4, [&](size_t row) {
                const int y = int(row);
                for (int x = 0; x < w * times; ++x) {
                    // Opacidad, luces fuertes y corrección pasan poco a poco de un punto al siguiente.
                    const float u = (float(x) + 0.5f) / float(times) - 0.5f, v = (float(y) + 0.5f) / float(times) - 0.5f;
                    const int i = int(std::floor(u)), j = int(std::floor(v));
                    const float a = u - float(i), b = v - float(j);
                    float alpha = 0, peak = 0;
                    Vec3 color = mean(x * part, y * part, part);
                    for (int q = 0; q < 2; ++q)
                        for (int p = 0; p < 2; ++p) {
                            const float share = (p ? a : 1 - a) * (q ? b : 1 - b);
                            alpha += share * source(tx + i + p, ty + j + q).w();
                            peak += share * peakOf(tx + i + p, ty + j + q);
                            color += share * drift[size_t(j + q + 1) * size_t(w + 2) + size_t(i + p + 1)];
                        }
                    color = color.cwiseMax(0.f) * (peak * alpha);
                    out.at(tx * times + x, ty * times + y) = Vec4(color.x(), color.y(), color.z(), alpha);
                }
            });
        }
    // La distancia y las normales no se inventan: se repiten.
    const auto repeated = [&](const auto& from, auto& to) {
        if (from.empty()) return;
        to.resize(out.color.size());
        parallelFor(size_t(out.height), 8, [&](size_t y) {
            for (int x = 0; x < out.width; ++x) to[out.index(x, int(y))] = from[in.index(x / times, int(y) / times)];
        });
    };
    repeated(in.depth, out.depth);
    repeated(in.normal, out.normal);
    return out;
}

}  // namespace ff
