#include "ff/files.h"
#include "ff/node_type.h"
#include "ff/sound.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <numbers>
#include <stdexcept>

namespace ff {
namespace {

constexpr int kRate = 48000;
constexpr float kCeiling = 0.97f;
constexpr double kClick = 0.004;  ///< Un corte seco en mitad de un sonido hace «clac».

Sound stereo(Sound s) {
    if (s.channels == 2) return s;
    Sound out{s.rate, 2, std::vector<float>(s.frames() * 2)};
    const auto channels = size_t(s.channels);
    for (size_t i = 0; i < s.frames(); ++i) {
        const float* in = s.samples.data() + i * channels;
        float left = in[0], right = in[0];
        if (channels > 2) {
            // Orden habitual del sonido envolvente: izquierda, derecha, centro, graves y detrás.
            const float center = in[2] * 0.707f;
            left = in[0] + center;
            right = in[1] + center;
            if (channels >= 6) left += in[4] * 0.707f, right += in[5] * 0.707f;
            left *= 0.6f, right *= 0.6f;
        }
        out.samples[2 * i] = left;
        out.samples[2 * i + 1] = right;
    }
    return out;
}

/// Baja el volumen un momento antes de cada pico que no cabría y lo recupera despacio.
void limit(std::vector<float>& samples) {
    const size_t frames = samples.size() / 2;
    const auto peak = [&](size_t i) { return std::max(std::abs(samples[2 * i]), std::abs(samples[2 * i + 1])); };
    bool loud = false;
    for (size_t i = 0; i < frames && !loud; ++i) loud = peak(i) > kCeiling;
    if (!loud) return;
    constexpr size_t kAhead = kRate / 200;  // 5 ms
    const float release = float(1 - std::exp(-1. / (0.12 * kRate)));
    std::deque<std::pair<size_t, float>> window;  // mínimos de lo que viene
    std::vector<float> recent(kAhead, 1.f);       // para bajar poco a poco y no de golpe
    double sum = double(kAhead);
    float held = 1;
    for (size_t i = 0, next = 0; i < frames; ++i) {
        for (; next < std::min(frames, i + kAhead); ++next) {
            const float need = std::min(1.f, kCeiling / std::max(peak(next), 1e-6f));
            while (!window.empty() && window.back().second >= need) window.pop_back();
            window.emplace_back(next, need);
        }
        while (window.front().first < i) window.pop_front();
        const float target = window.front().second;
        held = target < held ? target : held + (target - held) * release;
        float& slot = recent[i % kAhead];
        sum += double(held) - double(slot);
        slot = held;
        // El promedio de lo que se ha pedido durante la espera llega justo a tiempo.
        const float gain = float(sum / double(kAhead));
        for (size_t c = 0; c < 2; ++c) samples[2 * i + c] = std::clamp(samples[2 * i + c] * gain, -kCeiling, kCeiling);
    }
}

/// Subida suave: a la mitad del tiempo suena a la mitad de su potencia.
float ramp(double t) { return t >= 1 ? 1.f : t <= 0 ? 0.f : float(std::sin(t * std::numbers::pi / 2)); }

}  // namespace

Sound mix(const std::vector<SoundCue>& cues, double seconds, std::stop_token stop) {
    Sound out{kRate, 2, {}};
    if (!(seconds > 0)) return out;
    if (seconds > 6 * 3600) throw std::runtime_error("La banda sonora dura demasiado: expórtala por partes");
    const auto frames = size_t(std::llround(seconds * kRate));
    out.samples.resize(frames * 2);

    // Cada archivo se lee una vez, y se suelta después de su último uso.
    std::map<std::filesystem::path, size_t> uses;
    for (const SoundCue& cue : cues)
        if (!cue.file.empty()) ++uses[cue.file];
    std::map<std::filesystem::path, Sound> loaded;
    for (const SoundCue& cue : cues) {
        if (stop.stop_requested()) throw Cancelled{};
        if (cue.file.empty()) continue;
        auto it = loaded.find(cue.file);
        if (it == loaded.end()) it = loaded.emplace(cue.file, resampled(stereo(loadSound(cue.file)), kRate)).first;
        const Sound& s = it->second;
        const auto length = int64_t(s.frames()), skip = int64_t(std::llround(std::max(0., cue.skip) * kRate)), start = int64_t(std::llround(cue.start * kRate));
        const int64_t available = cue.loop ? std::numeric_limits<int64_t>::max() / 4 : length - skip;
        const int64_t own = cue.seconds > 0 ? std::min(available, int64_t(std::llround(cue.seconds * kRate))) : available, count = std::min(own, int64_t(frames) - start);
        const bool cutStart = skip > 0, cutEnd = cue.loop || count < available;
        // Si lo que se corta es la mezcla, el sonido todavía no se estaba yendo. Lo que se repite sin fin termina con ella.
        const bool leaves = count == own || (cue.loop && cue.seconds <= 0);
        const double in = std::max(cue.fadeIn, cutStart ? kClick : 0) * kRate, fade = std::max(leaves ? cue.fadeOut : 0, cutEnd ? kClick : 0) * kRate;
        for (int64_t i = std::max<int64_t>(0, -start); i < count; ++i) {
            const auto from = size_t(cue.loop ? (skip + i) % length : skip + i), to = size_t(start + i);
            float gain = cue.volume;
            if (double(i) < in) gain *= ramp(double(i) / in);
            if (double(count - 1 - i) < fade) gain *= ramp(double(count - 1 - i) / fade);
            out.samples[2 * to] += s.samples[2 * from] * gain;
            out.samples[2 * to + 1] += s.samples[2 * from + 1] * gain;
        }
        if (--uses[cue.file] == 0) loaded.erase(it);
    }
    limit(out.samples);
    return out;
}

}  // namespace ff
