#include "ff/render/path_tracer.h"

#include "ff/ai.h"

#include "film_look.h"
#include "gpu_tracer.h"
#include "light_tracer.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

namespace ff {

struct PathTracer::Impl : LightTracer {
    std::unique_ptr<GpuTracer> gpu;  ///< Nulo si se calcula en el procesador.
    std::string deviceName, gpuProblem;
    // Resultado
    int samples = 0;
    std::vector<Vec3> color, albedo, normal;
    std::vector<float> squares, depth, alpha, usual;  ///< `usual`: distancia más vista en cada píxel.
    std::vector<int32_t> votes;

    Impl(const Geometry& g, const OrbitCamera& view, int w, int h, bool clear, RenderDevice device) : LightTracer(g, view, w, h, clear) {
        if (device != RenderDevice::Cpu) {
            try {
                gpu = std::make_unique<GpuTracer>(*this, device == RenderDevice::Gpu);
                deviceName = gpu->deviceName();
            } catch (const std::runtime_error& e) {
                gpuProblem = e.what();
            } catch (const std::bad_alloc&) {
                gpuProblem = "No hay memoria para preparar la escena de la tarjeta gráfica";
            }
        }
        if (!gpu) prepareCpu();
        const size_t n = size_t(w) * size_t(h);
        color.assign(n, Vec3::Zero());
        albedo = normal = color;
        squares.assign(n, 0);
        depth = alpha = squares;
        usual.assign(n, std::numeric_limits<float>::infinity());
        votes.assign(n, 0);
    }

    void prepareCpu() {
        deviceName = "Procesador";
        prepare();
    }

    bool addSample(std::stop_token stop) {
        const size_t n = color.size();
        std::vector<PixelSample> pass(n);
        const SampleKey key{uint64_t(samples)};
        if (gpu) {
            try {
                if (!gpu->sample(key, pass, stop)) return false;
            } catch (const std::runtime_error& e) {
                // Lo ya acumulado vale: se sigue en el procesador desde aquí.
                gpuProblem = e.what();
                gpu.reset();
                prepareCpu();
            }
        }
        if (!gpu) tracePass(key, pass, stop);
        if (stop.stop_requested()) return false;
        tbb::parallel_for(tbb::blocked_range<size_t>(0, n, 4096), [&](const tbb::blocked_range<size_t>& range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                const PixelSample& s = pass[i];
                const Vec3 c = s.light.allFinite() ? s.light : Vec3(Vec3::Zero());
                color[i] += c;
                const float l = luminance(c);
                squares[i] += l * l;
                albedo[i] += s.albedo;
                if (s.normal.allFinite()) normal[i] += s.normal;
                depth[i] += s.depth;
                alpha[i] += s.alpha;
                // Por votación, sin guardar todas: gana la distancia que ve la mayoría de las muestras.
                const float d = s.depth > 0 ? s.depth : std::numeric_limits<float>::infinity();
                const bool same = d == usual[i] || std::abs(d - usual[i]) < 0.03f * d;
                if (same) ++votes[i];
                else if (votes[i] > 0) --votes[i];
                else {
                    usual[i] = d;
                    votes[i] = 1;
                }
            }
        });
        ++samples;
        return true;
    }

    void tracePass(const SampleKey& key, std::vector<PixelSample>& pass, const std::stop_token& stop) const {
        const auto sample = uint64_t(samples);
        tbb::parallel_for(0, height, [&](int y) {
            if (stop.stop_requested()) return;
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * size_t(width) + size_t(x);
                Dice dice(i, sample), fixed(i, ~0ull);
                const auto spread = [&](float advance) {
                    const float v = fixed() + advance;
                    return v - std::floor(v);
                };
                const float px = float(x) + spread(key.x), py = float(y) + spread(key.y);
                pass[i].light = trace(cameraRay(px, py, dice), dice, pass[i]);
            }
        });
    }

    /// Suaviza el grano sin cruzar bordes, guiándose por el color, la forma y el
    /// ruido que se ha medido en cada píxel. Con fondo transparente, el color no
    /// va multiplicado por la opacidad.
    /// Con la red neuronal; si falta su archivo, a la manera sencilla.
    std::vector<Vec3> cleaned(std::stop_token stop) const {
        const auto count = float(samples);
        RenderLayers layers{width, height, color, albedo, normal};
        for (size_t i = 0; i < color.size(); ++i) {
            // Con fondo transparente solo cuentan las muestras que han dado con algo.
            const float seen = transparent ? std::max(alpha[i], 1e-3f) : count;
            layers.color[i] /= seen;
            layers.albedo[i] = (layers.albedo[i] - Vec3::Constant(count - (transparent ? alpha[i] : count))) / seen;
            layers.normal[i] /= seen;
        }
        if (transparent) spread(layers);
        try {
            return cleanRender(layers, stop);
        } catch (const std::runtime_error&) {
            return stop.stop_requested() ? color : cleanedSimply(std::move(stop));
        }
    }

    /// Continúa el objeto un poco por fuera, para que la limpieza no mezcle sus bordes con el vacío.
    void spread(RenderLayers& layers) const {
        std::vector<char> full(color.size());
        for (size_t i = 0; i < full.size(); ++i) {
            full[i] = alpha[i] > 0;
            if (!full[i]) layers.color[i] = layers.albedo[i] = layers.normal[i] = Vec3::Zero();
        }
        for (int step = 0; step < 16; ++step) {
            const std::vector<char> before = full;
            tbb::parallel_for(0, height, [&](int y) {
                for (int x = 0; x < width; ++x) {
                    const size_t i = size_t(y) * size_t(width) + size_t(x);
                    if (before[i]) continue;
                    Vec3 sums[3] = {Vec3::Zero(), Vec3::Zero(), Vec3::Zero()};
                    int found = 0;
                    for (int v = std::max(y - 1, 0); v <= std::min(y + 1, height - 1); ++v)
                        for (int u = std::max(x - 1, 0); u <= std::min(x + 1, width - 1); ++u) {
                            const size_t j = size_t(v) * size_t(width) + size_t(u);
                            if (!before[j]) continue;
                            sums[0] += layers.color[j], sums[1] += layers.albedo[j], sums[2] += layers.normal[j];
                            ++found;
                        }
                    if (!found) continue;
                    layers.color[i] = sums[0] / float(found), layers.albedo[i] = sums[1] / float(found), layers.normal[i] = sums[2] / float(found);
                    full[i] = 1;
                }
            });
        }
    }

    std::vector<Vec3> cleanedSimply(std::stop_token stop) const {
        const auto count = float(samples);
        const size_t n = color.size();
        std::vector<Vec3> now(n), next(n), base(n), direction(n);
        std::vector<float> noise(n), nextNoise(n), depths(n);
        for (size_t i = 0; i < n; ++i) {
            // Con fondo transparente solo cuentan las muestras que han dado con algo.
            const float seen = transparent ? std::max(alpha[i], 1e-3f) : count;
            base[i] = ((albedo[i] - Vec3::Constant(count - seen)) / seen).cwiseMax(0.02f);
            direction[i] = normal[i] / seen;
            depths[i] = depth[i] / seen;
            now[i] = (color[i] / seen).cwiseQuotient(base[i]);
            const float mean = luminance(color[i]) / count, scale = std::max(luminance(base[i]), 0.02f);
            noise[i] = samples > 1 ? std::max(squares[i] / count - mean * mean, 0.f) / (count - 1) / (scale * scale) : 1.f;
        }
        // Los puntos sueltos muy brillantes no se pueden repartir: se igualan a su entorno.
        std::vector<Vec3> raw = now;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * size_t(width) + size_t(x);
                const float l = luminance(raw[i]);
                if (std::sqrt(noise[i]) < 0.2f * l) continue;
                float limit = 0;
                for (int v = std::max(y - 1, 0); v <= std::min(y + 1, height - 1); ++v)
                    for (int u = std::max(x - 1, 0); u <= std::min(x + 1, width - 1); ++u)
                        if (u != x || v != y) limit = std::max(limit, luminance(raw[size_t(v) * size_t(width) + size_t(u)]));
                if (l > limit && limit > 0) now[i] *= limit / l;
            }
        const float kernel[3] = {0.375f, 0.25f, 0.0625f};
        for (int step = 1; step <= 16; step *= 2) {
            tbb::parallel_for(0, height, [&](int y) {
                if (stop.stop_requested()) return;
                for (int x = 0; x < width; ++x) {
                    const size_t i = size_t(y) * size_t(width) + size_t(x);
                    // El ruido medido también es ruidoso: se promedia con sus vecinos.
                    float around = 0, weights = 0;
                    for (int v = std::max(y - 1, 0); v <= std::min(y + 1, height - 1); ++v)
                        for (int u = std::max(x - 1, 0); u <= std::min(x + 1, width - 1); ++u) {
                            around += noise[size_t(v) * size_t(width) + size_t(u)];
                            ++weights;
                        }
                    const float tolerance = 3 * std::sqrt(around / weights) + 1e-4f, l = luminance(now[i]);
                    Vec3 sum = Vec3::Zero();
                    float total = 0, spread = 0;
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dx = -2; dx <= 2; ++dx) {
                            const int u = x + dx * step, v = y + dy * step;
                            if (u < 0 || v < 0 || u >= width || v >= height) continue;
                            const size_t j = size_t(v) * size_t(width) + size_t(u);
                            const float exponent = std::abs(luminance(now[j]) - l) / tolerance +
                                                   (base[j] - base[i]).squaredNorm() * 200 + (direction[j] - direction[i]).squaredNorm() * 12 +
                                                   std::abs(depths[j] - depths[i]) / (0.02f * float(step) * std::max(std::max(depths[i], depths[j]), 1e-3f));
                            const float w = kernel[std::abs(dx)] * kernel[std::abs(dy)] * std::exp(-exponent) * (transparent ? alpha[j] / count : 1.f);
                            sum += now[j] * w;
                            total += w;
                            spread += w * w * noise[j];
                        }
                    if (!(total > 0)) {
                        next[i] = now[i];
                        nextNoise[i] = noise[i];
                        continue;
                    }
                    next[i] = sum / total;
                    nextNoise[i] = spread / (total * total);
                }
            });
            now.swap(next);
            noise.swap(nextNoise);
        }
        for (size_t i = 0; i < n; ++i) now[i] = now[i].cwiseProduct(base[i]);
        return now;
    }
};

PathTracer::PathTracer(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, int width, int height, bool transparent, RenderDevice device)
    : impl_(std::make_unique<Impl>(*geometry, view, width, height, transparent, device)) {}
PathTracer::~PathTracer() = default;

bool PathTracer::addSample(std::stop_token stop) { return impl_->addSample(std::move(stop)); }
int PathTracer::samples() const { return impl_->samples; }
bool PathTracer::onGpu() const { return bool(impl_->gpu); }
const std::string& PathTracer::deviceName() const { return impl_->deviceName; }
const std::string& PathTracer::gpuProblem() const { return impl_->gpuProblem; }

Image PathTracer::image(bool denoise, std::stop_token stop) const { return picture(denoise, std::move(stop)).image(); }

Picture PathTracer::picture(bool denoise, std::stop_token stop) const {
    const Impl& s = *impl_;
    Picture out(s.width, s.height);
    out.depth = s.usual;
    out.normal.assign(out.color.size(), Vec3::Zero());
    if (s.samples == 0) {
        std::fill(out.color.begin(), out.color.end(), Vec4::Ones());
        return out;
    }
    const std::vector<Vec3> pixels = denoise ? s.cleaned(std::move(stop)) : s.color;
    const float light = std::clamp(s.scene.fade, 0.f, 1.f);
    const float scale = s.brightness / (denoise ? 1.f : float(s.samples));
    tbb::parallel_for(size_t(0), pixels.size(), [&](size_t i) {
        const float alpha = s.transparent ? s.alpha[i] / float(s.samples) : 1.f;
        if (const float n = s.normal[i].norm(); n > 0) out.normal[i] = s.normal[i] / n;
        if (!(alpha > 0)) return;
        out.color[i].head<3>() = filmTone(pixels[i] * (scale / (denoise ? 1.f : alpha))) * (alpha * light);
        out.color[i].w() = alpha;
    });
    return out;
}

}  // namespace ff
