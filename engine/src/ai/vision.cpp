#include "ai/vision.h"

#include "ai/net.h"
#include "parallel.h"

#include <cmath>

namespace ff::ai {
namespace {

/// Media de cada punto con los que tiene a `r` o menos, sin salirse. Tarda lo mismo con cualquier radio.
void average(std::vector<float>& v, int width, int height, int r) {
    const auto line = [r](auto&& get, auto&& set, int n) {
        thread_local std::vector<double> sum;
        sum.assign(size_t(n) + 1, 0);
        for (int i = 0; i < n; ++i) sum[size_t(i) + 1] = sum[size_t(i)] + double(get(i));
        for (int i = 0; i < n; ++i) {
            const int a = std::max(0, i - r), b = std::min(n, i + r + 1);
            set(i, float((sum[size_t(b)] - sum[size_t(a)]) / (b - a)));
        }
    };
    parallelFor(size_t(height), 8, [&](size_t y) {
        float* row = v.data() + y * size_t(width);
        line([&](int i) { return row[i]; }, [&](int i, float x) { row[i] = x; }, width);
    });
    parallelFor(size_t(width), 8, [&](size_t x) {
        line([&](int i) { return v[size_t(i) * size_t(width) + x]; }, [&](int i, float value) { v[size_t(i) * size_t(width) + x] = value; }, height);
    });
}

/// Ajusta una máscara borrosa a los bordes de la imagen («filtro guiado»).
std::vector<float> refined(const std::vector<float>& mask, const std::vector<float>& guide, int width, int height, int r, float smoothness) {
    const size_t n = mask.size();
    std::vector<float> meanG = guide, meanM = mask, both(n), square(n), a(n), b(n);
    for (size_t i = 0; i < n; ++i) both[i] = guide[i] * mask[i], square[i] = guide[i] * guide[i];
    for (auto* v : {&meanG, &meanM, &both, &square}) average(*v, width, height, r);
    for (size_t i = 0; i < n; ++i) {
        a[i] = (both[i] - meanG[i] * meanM[i]) / (std::max(square[i] - meanG[i] * meanG[i], 0.f) + smoothness);
        b[i] = meanM[i] - a[i] * meanG[i];
    }
    average(a, width, height, r);
    average(b, width, height, r);
    for (size_t i = 0; i < n; ++i) a[i] = std::clamp(a[i] * guide[i] + b[i], 0.f, 1.f);
    return a;
}

/// La imagen como se ve en pantalla, reducida haciendo medias.
Tensor reduced(const Picture& in, int width, int height) {
    Tensor out(3, height, width);
    parallelFor(size_t(height), 8, [&](size_t row) {
        const int y = int(row), y0 = int(int64_t(y) * in.height / height), y1 = std::max(y0 + 1, int(int64_t(y + 1) * in.height / height));
        for (int x = 0; x < width; ++x) {
            const int x0 = int(int64_t(x) * in.width / width), x1 = std::max(x0 + 1, int(int64_t(x + 1) * in.width / width));
            Vec3 sum = Vec3::Zero();
            for (int j = y0; j < y1; ++j)
                for (int i = x0; i < x1; ++i) sum += seen(in.at(i, j)) * std::clamp(in.at(i, j).w(), 0.f, 1.f);
            for (int k = 0; k < 3; ++k) out.plane(k)[row * size_t(width) + size_t(x)] = sum[k] / float((y1 - y0) * (x1 - x0));
        }
    });
    return out;
}

/// Resta los valores medios de las fotos con las que aprendieron los modelos.
Tensor normalized(Tensor t) {
    constexpr float middle[] = {0.485f, 0.456f, 0.406f}, spread[] = {0.229f, 0.224f, 0.225f};
    for (int k = 0; k < 3; ++k)
        for (size_t i = 0; i < t.area(); ++i) t.plane(k)[i] = (t.plane(k)[i] - middle[k]) / spread[k];
    return t;
}

std::vector<float> enlarged(const Tensor& small, int width, int height) {
    std::vector<float> out(size_t(width) * size_t(height));
    parallelFor(size_t(height), 8, [&](size_t y) {
        const auto place = [](int i, int n, int from) { return std::clamp((float(i) + 0.5f) * float(from) / float(n) - 0.5f, 0.f, float(from - 1)); };
        const float v = place(int(y), height, small.height);
        const int j = std::min(int(v), small.height - 2);
        for (int x = 0; x < width; ++x) {
            const float u = place(x, width, small.width);
            const int i = std::min(int(u), small.width - 2);
            const float *p = small.values.data() + size_t(j) * size_t(small.width) + size_t(i), *q = p + small.width;
            const float up = p[0] + (p[1] - p[0]) * (u - float(i)), down = q[0] + (q[1] - q[0]) * (u - float(i));
            out[y * size_t(width) + size_t(x)] = up + (down - up) * (v - float(j));
        }
    });
    return out;
}

std::vector<float> brightness(const Picture& in) {
    std::vector<float> out(in.color.size());
    parallelFor(out.size(), 4096, [&](size_t i) { out[i] = seen(in.color[i]).dot(Vec3(0.299f, 0.587f, 0.114f)); });
    return out;
}

}  // namespace

std::vector<float> objectMask(const Picture& in, bool refine, std::stop_token stop, float* confidence) {
    constexpr int kSide = 320;  // el tamaño con el que aprendió el modelo
    Tensor small = reduced(in, kSide, kSide);
    const float top = std::max(*std::max_element(small.values.begin(), small.values.end()), 1e-6f);
    for (float& v : small.values) v /= top;
    const Tensor found = Net::shared("fondo")->run(normalized(std::move(small)), stop);
    const auto [low, high] = std::minmax_element(found.values.begin(), found.values.end());
    const float from = *low, range = *high - *low;
    if (confidence) *confidence = *high;
    std::vector<float> mask = enlarged(found, in.width, in.height);
    for (float& v : mask) v = range > 1e-6f ? std::clamp((v - from) / range, 0.f, 1.f) : 0.f;
    if (refine) mask = refined(mask, brightness(in), in.width, in.height, std::max(1, std::max(in.width, in.height) * 4 / kSide), 1e-3f);
    return mask;
}

std::vector<float> closeness(const Picture& in, bool refine, std::stop_token stop) {
    // El lado corto a 256, como aprendió el modelo, y los dos múltiplos de 32.
    const float shrink = 256.f / float(std::min(in.width, in.height));
    const auto side = [&](int n) { return std::clamp(int(std::lround(float(n) * shrink / 32)) * 32, 256, 640); };
    const Tensor found = Net::shared("profundidad")->run(normalized(reduced(in, side(in.width), side(in.height))), stop);
    const auto [low, high] = std::minmax_element(found.values.begin(), found.values.end());
    std::vector<float> close = enlarged(found, in.width, in.height);
    const float from = *low, range = std::max(*high - *low, 1e-6f);
    for (float& v : close) v = std::clamp((v - from) / range, 0.f, 1.f);
    if (refine) close = refined(close, brightness(in), in.width, in.height, std::max(1, std::max(in.width, in.height) / 100), 1e-4f);
    return close;
}

}  // namespace ff::ai
