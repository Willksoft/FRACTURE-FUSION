// Limpieza del grano. Los pesos y los ajustes de luz son los de Open Image Denoise
// (Intel, licencia Apache 2.0); la red se calcula con ai::Net.
#include "ai/net.h"
#include "ff/ai.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ff {
namespace {

constexpr float kBrightest = 65504;

/// Escala de brillo en la que la vista distingue igual todos los pasos.
float forward(float y) {
    if (y <= 1.57945760e-06f) return 1.41283765e+03f * y;
    if (y <= 3.22087631e-02f) return 1.64593172f * std::pow(y, 4.31384981e-01f) - 2.94139609e-03f;
    return 1.92653254e-01f * std::log(y + 6.26026094e-03f) + 9.98620152e-01f;
}
float inverse(float x) {
    if (x <= 2.23151711e-03f) return x / 1.41283765e+03f;
    if (x <= 3.70974749e-01f) return std::pow((x + 2.94139609e-03f) / 1.64593172f, 1 / 4.31384981e-01f);
    return std::exp((x - 9.98620152e-01f) / 1.92653254e-01f) - 6.26026094e-03f;
}

float sane(float v, float high) { return v > 0 ? std::min(v, high) : 0.f; }  // también quita los valores imposibles

/// Sitio dentro de la imagen que se ve en un espejo puesto en su borde.
int mirrored(int at, int size) {
    if (at < 0) at = -1 - at;
    if (at >= size) at = 2 * size - 1 - at;
    return std::clamp(at, 0, size - 1);
}

/// Brillo medio de la escena, por cuadros, para llevarla a uno conocido.
float exposure(const RenderLayers& in) {
    constexpr int kBin = 16;
    const int rows = (in.height + kBin - 1) / kBin, columns = (in.width + kBin - 1) / kBin;
    double sum = 0;
    int count = 0;
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns; ++c) {
            const int y0 = r * in.height / rows, y1 = (r + 1) * in.height / rows, x0 = c * in.width / columns, x1 = (c + 1) * in.width / columns;
            double light = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const Vec3& v = in.color[size_t(y) * size_t(in.width) + size_t(x)];
                    light += double(0.212671f * sane(v.x(), kBrightest) + 0.715160f * sane(v.y(), kBrightest) + 0.072169f * sane(v.z(), kBrightest));
                }
            light /= double((y1 - y0) * (x1 - x0));
            if (light > 1e-8) sum += std::log2(light), ++count;
        }
    return count ? float(0.18 / std::exp2(sum / count)) : 1.f;
}

}  // namespace

std::vector<Vec3> cleanRender(const RenderLayers& in, std::stop_token stop) {
    const size_t n = size_t(in.width) * size_t(in.height);
    if (in.width < 1 || in.height < 1 || in.color.size() != n || in.albedo.size() != n || in.normal.size() != n)
        throw std::runtime_error("Las capas del render no tienen el mismo tamaño");
    const auto net = ai::Net::shared("grano");
    const float scale = exposure(in), top = forward(kBrightest);
    std::vector<Vec3> out(n);
    // Las imágenes grandes van por trozos que se solapan, para no gastar demasiada memoria.
    constexpr int kWidest = 1400, kTallest = 800, kMargin = 96, kRim = 8, kAlign = 16;
    const auto share = [](int size, int most) { return (size + (size + most - 1) / most - 1) / ((size + most - 1) / most); };
    const int across = share(in.width, kWidest), down = share(in.height, kTallest);
    const auto up = [](int v) { return (v + kAlign - 1) / kAlign * kAlign; };
    for (int ty = 0; ty < in.height; ty += down)
        for (int tx = 0; tx < in.width; tx += across) {
            const int w = std::min(across, in.width - tx), h = std::min(down, in.height - ty);
            // La red ve negro lo que hay fuera, y ensuciaría los bordes: la imagen se continúa un poco, como en un espejo.
            const int x0 = std::max(-kRim, tx - kMargin), y0 = std::max(-kRim, ty - kMargin);
            const int x1 = std::min(in.width + kRim, tx + w + kMargin), y1 = std::min(in.height + kRim, ty + h + kMargin);
            ai::Tensor tile(9, up(y1 - y0), up(x1 - x0));
            parallelFor(size_t(tile.height), 8, [&](size_t row) {
                const int y = mirrored(y0 + int(row), in.height);
                for (int x = 0; x < tile.width; ++x) {
                    const size_t from = size_t(y) * size_t(in.width) + size_t(mirrored(x0 + x, in.width)), to = row * size_t(tile.width) + size_t(x);
                    for (int k = 0; k < 3; ++k) {
                        tile.plane(k)[to] = forward(sane(in.color[from][k] * scale, kBrightest)) / top;
                        tile.plane(3 + k)[to] = sane(in.albedo[from][k], 1);
                        tile.plane(6 + k)[to] = sane(in.normal[from][k] * 0.5f + 0.5f, 1);
                    }
                }
            });
            const ai::Tensor clean = net->run(std::move(tile), stop);
            parallelFor(size_t(h), 8, [&](size_t row) {
                const size_t y = size_t(ty) + row;
                for (int x = tx; x < tx + w; ++x) {
                    const size_t from = (y - size_t(y0)) * size_t(clean.width) + size_t(x - x0);
                    for (int k = 0; k < 3; ++k) out[y * size_t(in.width) + size_t(x)][k] = std::max(inverse(clean.plane(k)[from] * top), 0.f) / scale;
                }
            });
        }
    return out;
}

}  // namespace ff
