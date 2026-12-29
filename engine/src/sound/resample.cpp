#include "sound/resample.h"

#include "ff/sound.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ff {
namespace {

constexpr int kSteps = 256;
constexpr double kZeros = 20, kBeta = 9;  // unos 90 dB de rechazo

double bessel(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40; ++k) sum += term *= (x / (2 * k)) * (x / (2 * k));
    return sum;
}

}  // namespace

Resampler::Resampler(double ratio) {
    // Al bajar la frecuencia hay que quitar antes lo que ya no cabe.
    const double cut = std::min(1., 1 / ratio) * (std::abs(ratio - 1) < 1e-9 ? 1 : 0.95);
    reach_ = int(std::ceil(kZeros / cut));
    table_.resize(size_t(reach_) * kSteps + 2);
    for (size_t i = 0; i < table_.size(); ++i) {
        const double x = double(i) / kSteps, t = std::min(1., x / reach_), angle = std::numbers::pi * x * cut;
        table_[i] = float(cut * (i == 0 ? 1 : std::sin(angle) / angle) * bessel(kBeta * std::sqrt(1 - t * t)) / bessel(kBeta));
    }
}

float Resampler::at(const float* samples, size_t frames, size_t stride, double position) const {
    const double base = std::floor(position);
    const auto first = int64_t(base) - reach_ + 1, last = int64_t(base) + reach_;
    double sum = 0;
    for (int64_t i = std::max<int64_t>(first, 0); i <= std::min(last, int64_t(frames) - 1); ++i) {
        const double x = std::abs(position - double(i)) * kSteps;
        const auto k = size_t(x);
        if (k + 1 >= table_.size()) continue;
        const float t = float(x - double(k));
        sum += double(samples[size_t(i) * stride] * (table_[k] + (table_[k + 1] - table_[k]) * t));
    }
    return float(sum);
}

std::vector<float> faster(const std::vector<float>& samples, double ratio) {
    if (std::abs(ratio - 1) < 1e-6) return samples;
    const Resampler r(ratio);
    std::vector<float> out(size_t(std::llround(double(samples.size()) / ratio)));
    for (size_t i = 0; i < out.size(); ++i) out[i] = r.at(samples.data(), samples.size(), 1, double(i) * ratio);
    return out;
}

Sound resampled(const Sound& sound, int rate) {
    if (rate == sound.rate) return sound;
    const double ratio = double(sound.rate) / rate;
    const Resampler r(ratio);
    const auto channels = size_t(sound.channels);
    Sound out{rate, sound.channels, {}};
    const auto frames = size_t(std::llround(double(sound.frames()) / ratio));
    out.samples.resize(frames * channels);
    for (size_t i = 0; i < frames; ++i)
        for (size_t c = 0; c < channels; ++c) out.samples[i * channels + c] = r.at(sound.samples.data() + c, sound.frames(), channels, double(i) * ratio);
    return out;
}

}  // namespace ff
