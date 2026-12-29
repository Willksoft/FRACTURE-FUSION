#include "voice/align.h"

#include "ff/node_type.h"
#include "ff/sound.h"
#include "voice/acoustics.h"
#include "voice/lips.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace ff::voice {
namespace {

constexpr int kRate = 16000, kHopSize = 160, kWindow = 400, kFft = 512, kBands = 26, kCepstra = 12;

void fft(std::vector<std::complex<float>>& v) {
    const size_t n = v.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(v[i], v[j]);
    }
    for (size_t size = 2; size <= n; size <<= 1) {
        const double angle = -2 * std::numbers::pi / double(size);
        for (size_t k = 0; k < size / 2; ++k) {
            const std::complex<float> turn(float(std::cos(angle * double(k))), float(std::sin(angle * double(k))));
            for (size_t i = k; i < n; i += size) {
                const auto other = v[i + size / 2] * turn;
                v[i + size / 2] = v[i] - other;
                v[i] += other;
            }
        }
    }
}

double mel(double hz) { return 2595 * std::log10(1 + hz / 700); }

/// Parecido entre lo que se oye y un sonido, en la primera o la segunda mitad de su duración.
float likeness(const std::array<float, kFeatures>& frame, int kind, int half) {
    float sum = 0;
    for (size_t k = 0; k < size_t(kFeatures); ++k) {
        const auto& g = kAcoustics[kind][half];
        const float d = (frame[k] - g.mean[k]) * g.precision[k];
        sum += std::log(g.precision[k]) - 0.5f * d * d;
    }
    return sum;
}

}  // namespace

int classOf(char32_t c) {
    switch (c) {
        case U' ': case U'.': case U',': case U';': case U':': case U'!': case U'?': case U'…': case U'—': return 0;
        case U'a': return 1;
        case U'e': return 2;
        case U'i': return 3;
        case U'o': return 4;
        case U'u': return 5;
        case U'j': case U'ɪ': return 6;
        case U'w': case U'ʊ': return 7;
        case U'p': return 8;
        case U't': return 9;
        case U'k': return 10;
        case U'b': case U'β': return 11;
        case U'd': case U'ð': return 12;
        case U'ɡ': case U'ɣ': return 13;
        case U'ʝ': case U'ʎ': return 14;
        case U'm': return 15;
        case U'n': case U'ŋ': return 16;
        case U'ɲ': return 17;
        case U'f': return 18;
        case U's': return 19;
        case U'θ': return 20;
        case U'x': return 21;
        case U'ʃ': return 22;
        case U'ʧ': return 23;
        case U'l': return 24;
        case U'r': return 25;
        case U'ɾ': return 26;
        default: return -1;
    }
}
int classCount() { return kClasses; }

Hearing listen(const std::vector<float>& samples, int rate) {
    const std::vector<float> x = resampled({rate, 1, samples}, kRate).samples;
    const size_t count = x.size() / kHopSize + 1;
    Hearing h;
    h.frames.resize(count);
    h.loud.resize(count);

    // Bandas repartidas como oye el oído.
    std::array<std::array<float, kFft / 2 + 1>, kBands> bank{};
    const double low = mel(100), high = mel(7600);
    const auto edge = [&](int k) { return 700 * (std::pow(10, (low + (high - low) * k / (kBands + 1)) / 2595) - 1); };
    for (int b = 0; b < kBands; ++b)
        for (int k = 0; k <= kFft / 2; ++k) {
            const double hz = double(k) * kRate / kFft, l = edge(b), c = edge(b + 1), r = edge(b + 2);
            bank[size_t(b)][size_t(k)] = float(std::max(0., std::min((hz - l) / (c - l), (r - hz) / (r - c))));
        }
    std::vector<std::complex<float>> spectrum(kFft);
    std::vector<float> energy(count);
    for (size_t i = 0; i < count; ++i) {
        std::fill(spectrum.begin(), spectrum.end(), 0.f);
        double sum = 0;
        for (int k = 0; k < kWindow; ++k) {
            const int64_t at = int64_t(i) * kHopSize + k - kWindow / 2;
            if (at < 1 || at >= int64_t(x.size())) continue;
            const float raw = x[size_t(at)];
            sum += double(raw) * double(raw);
            // Se realzan los agudos, donde están las consonantes.
            spectrum[size_t(k)] = (raw - 0.97f * x[size_t(at - 1)]) * float(0.54 - 0.46 * std::cos(2 * std::numbers::pi * k / (kWindow - 1)));
        }
        fft(spectrum);
        std::array<float, kBands> bands{};
        for (int b = 0; b < kBands; ++b) {
            float v = 1e-7f;
            for (size_t k = 0; k <= kFft / 2; ++k) v += bank[size_t(b)][k] * std::norm(spectrum[k]);
            bands[size_t(b)] = std::log(v);
        }
        for (int c = 0; c < kCepstra; ++c) {
            double v = 0;
            for (int b = 0; b < kBands; ++b) v += double(bands[size_t(b)]) * std::cos(std::numbers::pi * (c + 1) * (b + 0.5) / kBands);
            h.frames[i][size_t(c)] = float(v / kBands * 2);
        }
        h.loud[i] = float(std::sqrt(sum / kWindow));
        energy[i] = float(std::log10(sum / kWindow + 1e-9));
    }
    // Cada micrófono y cada garganta tienen su color: se descuenta el habitual.
    std::vector<float> sorted = energy;
    std::sort(sorted.begin(), sorted.end());
    const float top = sorted[sorted.size() * 95 / 100];
    std::array<double, kCepstra> usual{};
    double heard = 0;
    for (size_t i = 0; i < count; ++i)
        if (energy[i] > top - 2.5f) {
            for (size_t c = 0; c < size_t(kCepstra); ++c) usual[c] += double(h.frames[i][c]);
            ++heard;
        }
    for (size_t i = 0; i < count; ++i) {
        for (size_t c = 0; c < size_t(kCepstra); ++c) h.frames[i][c] -= float(usual[c] / std::max(heard, 1.));
        h.frames[i][kCepstra] = std::max(energy[i] - top, -5.f);
    }
    constexpr size_t half = kFeatures / 2;
    for (size_t i = 0; i < count; ++i)
        for (size_t c = 0; c < half; ++c) h.frames[i][half + c] = (h.frames[std::min(i + 2, count - 1)][c] - h.frames[i < 2 ? 0 : i - 2][c]) / 4;
    const float loudest = std::max(std::pow(10.f, top / 2), 1e-4f);
    for (float& v : h.loud) v = std::min(1.f, v / loudest);
    return h;
}

std::vector<Speech::Phone> align(const Hearing& hearing, std::u32string_view text, std::stop_token stop) {
    // Un silencio que puede faltar entre palabra y palabra, y siempre al principio y al final.
    std::vector<Speech::Phone> phones{{}};
    bool stressed = false;
    for (char32_t c : text) {
        if (c == U'ˈ') stressed = true;
        const int kind = classOf(c);
        if (kind < 0 || (kind == 0 && phones.back().sound == U' ')) continue;
        phones.push_back({kind == 0 ? U' ' : c, 0, 0, stressed});
        stressed = false;
    }
    if (phones.back().sound != U' ') phones.push_back({});
    const size_t count = phones.size(), frames = hearing.frames.size();
    if (count < 3 || frames < count) return {};

    // Camino más probable. Cada sonido son dos estados, el principio y el final, de un
    // centésimo de segundo como mínimo cada uno.
    const size_t states = count * 2;
    constexpr float kNever = -std::numeric_limits<float>::infinity();
    std::vector<float> best(states, kNever), next(states);
    std::vector<uint8_t> from(states * frames);  // cuántos estados se avanza
    std::vector<int> kinds(count);
    for (size_t i = 0; i < count; ++i) kinds[i] = classOf(phones[i].sound);
    std::array<std::array<float, 2>, kClasses> score{};
    std::array<float, kClasses> leave{};
    for (size_t k = 0; k < leave.size(); ++k) leave[k] = std::log(1 - std::exp(kStay[k]));
    for (size_t f = 0; f < frames; ++f) {
        if (f % 256 == 0 && stop.stop_requested()) throw Cancelled{};
        for (int k = 0; k < kClasses; ++k)
            for (int half = 0; half < 2; ++half) score[size_t(k)][size_t(half)] = likeness(hearing.frames[f], k, half);
        for (size_t s = 0; s < states; ++s) {
            const size_t i = s / 2;
            float value = best[s] + kStay[kinds[i]];
            uint8_t step = 0;
            const auto consider = [&](size_t back) {
                if (s < back || best[s - back] == kNever) return;
                const float other = best[s - back] + leave[size_t(kinds[(s - back) / 2])];
                if (other > value) value = other, step = uint8_t(back);
            };
            consider(1);
            // Se salta el silencio de en medio.
            if (s % 2 == 0 && i >= 2 && kinds[i - 1] == 0) consider(3);
            if (f == 0) value = s < 3 && s != 1 ? 0 : kNever;
            next[s] = value + score[size_t(kinds[i])][s % 2];
            from[f * states + s] = step;
        }
        std::swap(best, next);
    }
    // Puede acabar en el silencio o en el último sonido.
    size_t s = best[states - 1] >= best[states - 3] ? states - 1 : states - 3;
    std::vector<int64_t> first(count, -1), last(count, -1);
    for (size_t f = frames; f-- > 0;) {
        const size_t i = s / 2;
        first[i] = int64_t(f);
        if (last[i] < 0) last[i] = int64_t(f);
        s -= from[f * states + s];
    }
    std::vector<Speech::Phone> out;
    for (size_t i = 0; i < count; ++i) {
        if (first[i] < 0) continue;
        // La medida f describe el instante f · 10 ms.
        phones[i].start = std::max(0.f, float((double(first[i]) - 0.5) * kStep));
        phones[i].end = float((double(last[i]) + 0.5) * kStep);
        out.push_back(phones[i]);
    }
    return out;
}

std::vector<Mouth> guessMouth(const Hearing& hearing) {
    const size_t count = hearing.frames.size();
    std::vector<std::array<float, Mouth::Count>> raw(count);
    for (size_t f = 0; f < count; ++f) {
        std::array<float, kClasses> chance{};
        float top = -std::numeric_limits<float>::infinity(), sum = 0;
        for (int k = 0; k < kClasses; ++k) {
            const float v = std::max(likeness(hearing.frames[f], k, 0), likeness(hearing.frames[f], k, 1));
            // Las medidas seguidas se parecen: contarlas todas daría una seguridad que no hay.
            chance[size_t(k)] = v * 0.35f + std::log(kShare[k]);
            top = std::max(top, chance[size_t(k)]);
        }
        for (int k = 0; k < kClasses; ++k) sum += chance[size_t(k)] = std::exp(chance[size_t(k)] - top);
        for (int k = 1; k < kClasses; ++k)
            for (size_t c = 0; c < Mouth::Count; ++c) raw[f][c] += chance[size_t(k)] / sum * shapeOf(kLetters[k])[c];
    }
    // La boca no puede saltar de una forma a otra en una centésima.
    std::vector<Mouth> out(count);
    for (size_t f = 0; f < count; ++f) {
        float weight = 0;
        for (int d = -5; d <= 5; ++d) {
            const int64_t at = int64_t(f) + d + 2;  // la boca va un poco por delante
            if (at < 0 || at >= int64_t(count)) continue;
            const float w = std::exp(-float(d * d) / 8);
            weight += w;
            for (size_t c = 0; c < Mouth::Count; ++c) out[f].amount[c] += raw[size_t(at)][c] * w;
        }
        const float voice = std::clamp(hearing.loud[f] * 6 - 0.2f, 0.f, 1.f);
        for (float& v : out[f].amount) v = std::min(1.f, v / std::max(weight, 1e-6f) * voice);
    }
    return out;
}

}  // namespace ff::voice
