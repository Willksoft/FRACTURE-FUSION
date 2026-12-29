#include "ff/foley.h"

#include "ff/node_type.h"
#include "words.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <functional>

namespace ff::foley {
namespace {

constexpr int kRate = 48000;
constexpr double kTau = 2 * kPi;

struct Luck {
    uint64_t s;
    explicit Luck(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
    uint32_t next() {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return uint32_t(s >> 32);
    }
    float unit() { return float(next() >> 8) / float(1 << 24); }
    float operator()(float lo, float hi) { return lo + (hi - lo) * unit(); }
    float noise() { return unit() * 2 - 1; }
};

/// Filtro de estado variable: da a la vez graves, medios y agudos.
struct Filter {
    float g = 0, k = 1, a = 0, b = 0, low = 0, band = 0, high = 0;
    Filter() = default;
    Filter(float hz, float q) { set(hz, q); }
    void set(float hz, float q) {
        g = std::tan(float(kPi) * std::clamp(hz, 8.f, 20000.f) / float(kRate));
        k = 1 / q;
    }
    void run(float x) {
        const float h = 1 / (1 + g * (g + k));
        band = h * (a + g * (x - b));
        low = b + g * band;
        high = x - k * band - low;
        a = 2 * band - a, b = 2 * low - b;
    }
    float lowOf(float x) { return run(x), low; }
    float bandOf(float x) { return run(x), band * k; }
    float highOf(float x) { return run(x), high; }
};

/// Ruido que se mueve despacio, entre 0 y 1.
struct Drift {
    Luck luck;
    float from, to, at = 0, step;
    Drift(uint64_t seed, float hz) : luck(seed), from(luck.unit()), to(luck.unit()), step(hz / float(kRate)) {}
    float next() {
        at += step;
        if (at >= 1) at -= 1, from = to, to = luck.unit();
        const float s = at * at * (3 - 2 * at);
        return from + (to - from) * s;
    }
};

float bang(double t, double attack, double decay) { return t < 0 ? 0 : float(std::min(1.0, t / attack) * std::exp(-std::max(0.0, t - attack) / decay)); }
float hump(double t, double length) { return t <= 0 || t >= length ? 0.f : float(std::pow(std::sin(kPi * t / length), 2)); }
float soft(float x) { return std::tanh(x); }

struct Track {
    size_t n;
    std::vector<float> left, right;
    std::stop_token stop;
    explicit Track(size_t frames, std::stop_token s) : n(frames), left(frames), right(frames), stop(std::move(s)) {}
    double seconds() const { return double(n) / kRate; }
    void put(size_t i, float v, float pan = 0) {
        if (i >= n) return;
        left[i] += v * std::sqrt(0.5f * (1 - pan)), right[i] += v * std::sqrt(0.5f * (1 + pan));
    }
    /// `f(t)` desde el segundo `from`.
    template <class F>
    void add(double from, double length, float pan, F f) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto first = int64_t(from * kRate), count = int64_t(length * kRate);
        for (int64_t i = std::max<int64_t>(0, -first); i < count && first + i < int64_t(n); ++i) {
            // Los últimos milisegundos se apagan, para que no haga clic.
            const float out = std::min(1.f, float(count - i) / 240);
            put(size_t(first + i), f(double(i) / kRate) * out, pan);
        }
    }
    /// Ruido distinto en cada oído: `f(t, ruido, oído)`.
    template <class F>
    void wide(Luck& luck, F f) {
        if (stop.stop_requested()) throw Cancelled{};
        for (size_t i = 0; i < n; ++i) {
            const double t = double(i) / kRate;
            left[i] += f(t, luck.noise(), 0), right[i] += f(t, luck.noise(), 1);
        }
    }
};

/// Algo que vibra al golpearlo: varios tonos que se apagan, según el material.
struct Modes {
    std::vector<std::array<float, 3>> list;  ///< Frecuencia, segundos, fuerza.
    float click;                             ///< Parte seca del golpe.
};
Modes modesOf(const std::string& material, float size, Luck& luck) {
    const float k = std::pow(2.f, (0.5f - size) * 3);
    const auto ring = [&](float base, std::initializer_list<float> ratios, float decay, float click) {
        Modes m;
        m.click = click;
        float gain = 1;
        for (const float r : ratios) {
            m.list.push_back({base * k * r * luck(0.97f, 1.03f), decay / std::pow(r, 0.7f), gain * luck(0.6f, 1.1f)});
            gain *= 0.78f;
        }
        return m;
    };
    if (material == "metal") return ring(310, {1, 1.59f, 2.14f, 2.83f, 3.9f, 5.2f, 6.7f, 8.4f}, 0.75f, 0.25f);
    if (material == "vidrio") return ring(1500, {1, 1.52f, 2.31f, 3.08f, 4.2f, 5.7f}, 0.32f, 0.2f);
    if (material == "piedra") return ring(420, {1, 1.8f, 2.9f, 4.1f}, 0.028f, 1);
    if (material == "tela") return ring(75, {1, 1.7f}, 0.05f, 0.35f);
    if (material == "hierba" || material == "grava" || material == "arena") return ring(65, {1}, 0.03f, 0.2f);
    return ring(170, {1, 1.63f, 2.4f, 3.5f, 4.9f}, 0.075f, 0.55f);
}

void hit(Track& out, double at, const std::string& material, float size, float power, float pan, Luck& luck) {
    const Modes m = modesOf(material, size, luck);
    double longest = 0.09;
    for (const auto& q : m.list) longest = std::max(longest, double(q[1]) * 6);
    Filter body(material == "metal" || material == "vidrio" ? 5200.f : material == "tela" ? 420.f : 2300.f, 0.7f);
    const float bright = 0.3f + 0.7f * power;
    out.add(at, longest, pan, [&](double t) {
        float v = 0;
        for (size_t i = 0; i < m.list.size(); ++i) v += m.list[i][2] * std::pow(bright, float(i) * 0.6f) * std::exp(-float(t) / m.list[i][1]) * float(std::sin(kTau * m.list[i][0] * t));
        return power * (v * 0.35f * std::min(1.f, float(t) * 2500) + m.click * body.lowOf(luck.noise()) * bang(t, 0.0006, 0.007));
    });
}

/// Pisada: talón, planta y lo que haya en el suelo.
void step(Track& out, double at, const std::string& material, float size, float power, float pan, Luck& luck) {
    const bool loose = material == "grava" || material == "hierba" || material == "arena";
    if (!loose) {
        hit(out, at, material, size + 0.15f, power * 0.75f, pan, luck);
        hit(out, at + luck(0.07f, 0.1f), material, size - 0.05f, power * 0.35f, pan, luck);
        Filter scuff(material == "metal" ? 3500.f : 1900.f, 0.8f);
        out.add(at + 0.02, 0.16, pan, [&](double t) { return power * 0.11f * scuff.bandOf(luck.noise()) * hump(t, 0.16); });
        return;
    }
    // Muchos granitos que crujen.
    const int grains = material == "grava" ? 70 : material == "hierba" ? 90 : 160;
    for (int i = 0; i < grains; ++i) {
        const float when = std::pow(luck.unit(), 1.3f) * (material == "arena" ? 0.26f : 0.2f), hz = material == "grava" ? luck(1400, 5200) : material == "hierba" ? luck(2800, 8500) : luck(900, 3600);
        const float gain = power * luck(0.05f, material == "grava" ? 0.4f : 0.12f), decay = material == "grava" ? luck(0.002f, 0.007f) : luck(0.004f, 0.012f);
        Filter f(hz, material == "grava" ? 4.f : 1.2f);
        out.add(at + when, decay * 7, pan + luck(-0.1f, 0.1f), [&](double t) { return gain * f.bandOf(luck.noise()) * bang(t, 0.0004, decay); });
    }
    hit(out, at, "tela", size, power * 0.5f, pan, luck);
}

/// Reverberación: ocho retardos que se realimentan.
void reverb(Track& t, float amount, float seconds) {
    if (amount <= 0.001f) return;
    constexpr std::array<int, 8> kLengths = {1423, 1777, 2137, 2557, 2999, 3541, 4099, 4691};
    std::array<std::vector<float>, 8> lines;
    std::array<float, 8> feed{}, dull{};
    std::array<size_t, 8> at{};
    for (size_t i = 0; i < 8; ++i) lines[i].assign(size_t(kLengths[i]), 0.f), feed[i] = std::pow(0.001f, float(kLengths[i]) / float(kRate) / seconds);
    Filter cutL(130, 0.7f), cutR(130, 0.7f);
    for (size_t i = 0; i < t.n; ++i) {
        std::array<float, 8> v;
        float sum = 0;
        for (size_t k = 0; k < 8; ++k) dull[k] += 0.42f * (lines[k][at[k]] - dull[k]), v[k] = dull[k] * feed[k], sum += v[k];
        const float l = t.left[i], r = t.right[i];
        float wetL = 0, wetR = 0;
        for (size_t k = 0; k < 8; ++k) {
            lines[k][at[k]] = (k % 2 ? r : l) * 0.5f + v[k] - sum * 0.25f;
            at[k] = (at[k] + 1) % lines[k].size();
            (k % 2 ? wetR : wetL) += v[k] * (k & 2 ? -1.f : 1.f);
        }
        t.left[i] = l * (1 - 0.5f * amount) + cutL.highOf(wetL) * amount * 0.9f;
        t.right[i] = r * (1 - 0.5f * amount) + cutR.highOf(wetR) * amount * 0.9f;
    }
}

/// Garganta de una criatura: pulsos graves irregulares por varios tubos resonantes.
void growl(Track& out, double from, double length, float base, float rough, const std::vector<std::array<float, 3>>& throat, float gain, Luck& luck) {
    std::vector<Filter> tubes;
    for (const auto& f : throat) tubes.emplace_back(f[0], f[1]);
    Drift wobble(luck.next(), 9), flutter(luck.next(), 31), breath(luck.next(), 5);
    double phase = 0, sub = 0;
    out.add(from, length, 0, [&](double t) {
        const double u = t / length;
        // Sube al principio y cae al final.
        const float hz = base * float(0.75 + 0.6 * std::sin(kPi * std::pow(u, 0.6))) * (1 + rough * 0.5f * (wobble.next() - 0.5f)) * (1 + rough * 0.25f * (flutter.next() - 0.5f));
        phase += hz / kRate, sub += hz * 0.5 / kRate;
        const float p = float(phase - std::floor(phase)), q = float(sub - std::floor(sub));
        const float pulse = std::exp(-p * 7) - 0.14f + 0.7f * (std::exp(-q * 6) - 0.16f), source = soft(2.5f * pulse) + luck.noise() * (0.1f + 0.45f * rough) * std::exp(-p * 2.5f);
        float v = 0;
        for (size_t i = 0; i < tubes.size(); ++i) v += throat[i][2] * tubes[i].bandOf(source);
        const float shape = float(std::min(1.0, t / (0.08 + 0.1 * length)) * std::pow(std::max(0.0, 1 - u), 0.7));
        return gain * soft(2.2f * v * shape * (0.75f + 0.5f * breath.next()));
    });
}

/// Explosión: golpe grave, estallido, cola de aire y escombros.
void explosion(Track& out, double at, float power, float size, Luck& luck) {
    const float deep = 95 - 55 * size;
    double phase = 0;
    out.add(at, 2.2 + 2 * size, 0, [&](double t) {
        phase += deep * (0.45 + 1.9 * std::exp(-t * 16)) / kRate;
        return 1.1f * soft(1.6f * float(std::sin(kTau * phase)) * bang(t, 0.003, 0.35 + 0.5 * size));
    });
    Filter crackL(2400, 0.6f), crackR(2400, 0.6f), roarL, roarR;
    Drift churn(luck.next(), 14);
    const double first = at;
    float hold = 1;
    int count = 0;
    out.wide(luck, [&](double t, float noise, int ear) {
        const double s = t - first;
        if (s < 0) return 0.f;
        if (ear == 0) {
            hold = 0.55f + 0.9f * churn.next();
            if (count++ % 32 == 0) {
                const float hz = 90 + 5200 * float(std::exp(-s * (5 - 2.5 * size))) + 500 * float(std::exp(-s * 1.1));
                roarL.set(hz, 0.6f), roarR.set(hz, 0.6f);
            }
        }
        const float blast = (ear ? crackR : crackL).highOf(noise) * bang(s, 0.0006, 0.018) * 1.3f * power;
        return blast + soft(2.6f * (ear ? roarR : roarL).lowOf(noise) * hold * bang(s, 0.004, 0.45 + 0.9 * size)) * 0.85f;
    });
    const int bits = int(50 + 160 * size);
    for (int i = 0; i < bits; ++i) {
        const double when = at + 0.12 + std::pow(luck.unit(), 1.5f) * (1.4 + 2.2 * size);
        const float hz = luck(350, 3800), gain = luck(0.02f, 0.16f) * power, decay = luck(0.006f, 0.035f);
        Filter f(hz, 3);
        out.add(when, decay * 6, luck(-0.8f, 0.8f), [&](double t) { return gain * f.bandOf(luck.noise()) * bang(t, 0.0008, decay); });
    }
}

void whoosh(Track& out, double from, double length, float low, float high, float gain, float peak, Luck& luck) {
    Filter a, b;
    int i = 0;
    const float side = luck.unit() < 0.5f ? -1.f : 1.f;
    const auto first = size_t(from * kRate), count = size_t(length * kRate);
    for (size_t k = 0; k < count && first + k < out.n; ++k) {
        const float u = float(k) / float(count), rise = u < peak ? u / peak : (1 - u) / (1 - peak), shape = rise * rise * (3 - 2 * rise);
        if (i++ % 16 == 0) a.set(low * std::pow(high / low, shape), 1.6f), b.set(low * 2.4f * std::pow(high / low, shape), 0.9f);
        const float n = luck.noise();
        out.put(first + k, gain * shape * (a.bandOf(n) * 1.8f + 0.5f * b.bandOf(n)), side * (u * 1.6f - 0.8f));
    }
}

/// Nota de cuerda pulsada o golpeada, tipo piano.
void pluck(Track& out, double at, double hz, float gain, float pan, double length, Luck& luck) {
    const double detune = 1 + luck(-0.0007f, 0.0007f);
    Filter felt(1300, 0.7f);
    out.add(at, length, pan, [&](double t) {
        float v = 0;
        for (int h = 1; h <= 7; ++h) {
            const double f = hz * h * std::sqrt(1 + 0.00035 * h * h);
            if (f > 9000) break;
            v += float((std::sin(kTau * f * t) + 0.6 * std::sin(kTau * f * detune * t)) * std::exp(-t * (0.7 + 0.45 * h) * std::pow(hz / 260, 0.35))) / std::pow(float(h), 1.45f);
        }
        return gain * (v * 0.5f * std::min(1.f, float(t) * 350) + 0.12f * felt.lowOf(luck.noise()) * bang(t, 0.001, 0.02));
    });
}

/// Nota larga, tipo sección de cuerdas.
void strings(Track& out, double at, double length, double hz, float gain, float pan, float bright, double attack, Luck& luck) {
    std::array<double, 5> phase{}, tune{};
    for (size_t i = 0; i < 5; ++i) phase[i] = luck.unit(), tune[i] = std::pow(2.0, luck(-9, 9) / 1200.0);
    Filter tone(float(std::min(9000.0, hz * 2 + 500 + 2600 * bright)), 0.7f), box(480, 0.8f);
    const double shake = luck(4.8f, 5.6f), offset = luck.unit();
    out.add(at, length, pan, [&](double t) {
        const double vibrato = 1 + 0.0032 * std::min(1.0, t / 1.2) * std::sin(kTau * (shake * t + offset));
        float v = 0;
        for (size_t i = 0; i < 5; ++i) {
            const double step = hz * tune[i] * vibrato / kRate;
            phase[i] += step;
            phase[i] -= std::floor(phase[i]);
            // Diente de sierra suavizado en el salto, para que no chille.
            double p = phase[i], s = 2 * p - 1;
            if (p < step) p /= step, s -= p + p - p * p - 1;
            else if (p > 1 - step) p = (p - 1) / step, s -= p * p + p + p + 1;
            v += float(s) * 0.2f;
        }
        const float shape = float(std::min(1.0, t / attack) * std::min(1.0, (length - t) / std::min(1.2, length * 0.4)));
        const float x = tone.lowOf(v);
        return gain * shape * (x + 0.5f * box.bandOf(x));
    });
}

double noteOf(int key) { return 440 * std::pow(2.0, (key - 69) / 12.0); }

/// Música: una progresión de acordes con cuerdas, piano y, si hace falta, percusión.
void music(Track& out, const std::string& mood, float power, Luck& luck) {
    struct Style {
        std::string_view mood;
        int root;
        std::array<std::array<int, 4>, 4> chords;  ///< Semitonos desde la tónica.
        double bar;
        float strings, piano, drums, bright;
    };
    static constexpr Style kStyles[] = {
        {"triste", 57, {{{0, 3, 7, 10}, {-4, 0, 3, 7}, {-9, -5, -2, 3}, {-2, 2, 5, 7}}}, 4.2, 0.5f, 0.8f, 0, 0.25f},
        {"alegre", 60, {{{0, 4, 7, 12}, {-5, -1, 2, 7}, {-3, 0, 4, 9}, {-7, -3, 0, 5}}}, 2.2, 0.35f, 0.9f, 0.25f, 0.6f},
        {"tension", 50, {{{0, 1, 7, 12}, {0, 3, 6, 12}, {-1, 2, 5, 11}, {0, 1, 6, 13}}}, 3.2, 0.75f, 0.12f, 0.5f, 0.45f},
        {"epica", 50, {{{0, 3, 7, 12}, {-4, 0, 3, 8}, {-9, -2, 3, 7}, {-2, 2, 5, 10}}}, 2.6, 1, 0.2f, 1, 0.9f},
        {"misterio", 52, {{{0, 3, 7, 14}, {1, 5, 8, 13}, {0, 3, 6, 11}, {-2, 1, 5, 10}}}, 4.6, 0.55f, 0.45f, 0, 0.3f},
        {"romantica", 60, {{{0, 4, 7, 11}, {-3, 0, 4, 7}, {-7, -3, 0, 4}, {-5, 0, 2, 7}}}, 3.8, 0.55f, 0.85f, 0, 0.4f},
    };
    const Style* style = &kStyles[0];
    for (const Style& s : kStyles)
        if (s.mood == mood) style = &s;
    const int root = style->root + int(luck(-2, 2.99f));
    const double total = out.seconds();
    int bar = 0, last = root + 12;
    for (double at = 0; at < total - 0.5; at += style->bar, ++bar) {
        const auto& chord = style->chords[size_t(bar) % 4];
        const float grow = float(std::min(1.0, 0.55 + 0.45 * at / std::max(8.0, total * 0.6)));
        const double held = std::min(style->bar * 1.35, total - at + 0.8);
        for (size_t i = 0; i < 4; ++i) strings(out, at, held, noteOf(root + chord[i] + (i == 0 ? -12 : 0)), style->strings * 0.16f * grow, float(i) * 0.4f - 0.6f, style->bright * (0.6f + 0.4f * power), style->bar * 0.28, luck);
        strings(out, at, held, noteOf(root + chord[0] - 24), style->strings * 0.2f * grow, 0, 0.1f, style->bar * 0.2, luck);
        const int notes = style->mood == "alegre" ? 8 : style->mood == "tension" ? 8 : 6;
        const double beat = style->bar / notes;
        for (int k = 0; k < notes; ++k) {
            if (style->piano > 0.05f && (style->mood != "misterio" || luck.unit() < 0.5f)) {
                static constexpr int kPattern[] = {0, 2, 1, 3, 2, 1, 3, 2};
                pluck(out, at + k * beat + luck(-0.012f, 0.012f), noteOf(root + chord[size_t(kPattern[k])] + (k == 0 ? -12 : 0)), style->piano * 0.16f * luck(0.75f, 1.05f), float(k % 3) * 0.25f - 0.25f, 3.2, luck);
            }
            if (style->mood == "tension" || (style->mood == "epica" && bar > 0))  // Ostinato.
                strings(out, at + k * beat * (style->mood == "epica" ? 1 : 1), beat * 0.62, noteOf(root - 12 + chord[size_t(k % 2 ? 0 : (k % 4 ? 1 : 0))]), 0.13f * grow, 0.45f, 0.7f, 0.012, luck);
        }
        // Melodía: notas del acorde, cerca de la anterior.
        if (bar % 2 == 0 || luck.unit() < 0.6f)
            for (int k = 0; k < 2; ++k) {
                int best = last;
                float cost = 1e9f;
                for (const int c : chord)
                    for (const int up : {12, 24}) {
                        const int key = root + c + up;
                        const float d = float(std::abs(key - last)) + (key == last ? 3.f : 0.f) + luck(0, 4);
                        if (d < cost) cost = d, best = key;
                    }
                last = best;
                if (style->mood == "tension") continue;
                const double when = at + style->bar * (k ? 0.5 : 0);
                if (style->piano > 0.5f) pluck(out, when, noteOf(best), 0.2f * grow, 0.1f, 3.6, luck);
                else strings(out, when, style->bar * 0.62, noteOf(best), 0.17f * grow, -0.2f, style->bright, 0.18, luck);
            }
        if (style->drums > 0.3f)
            for (const double k : {0.0, 0.5, 0.75}) {
                if (style->mood == "tension" && k > 0) continue;
                double phase = 0;
                const float gain = 0.5f * style->drums * grow * (k == 0 ? 1 : 0.6f);
                Filter skin(900, 0.7f);
                out.add(at + style->bar * k, 1.1, 0, [&](double t) {
                    phase += (52 + 60 * std::exp(-t * 30)) / kRate;
                    return gain * (float(std::sin(kTau * phase)) * bang(t, 0.002, 0.26) + 0.35f * skin.lowOf(luck.noise()) * bang(t, 0.001, 0.03));
                });
            }
    }
}

void chirp(Track& out, double at, Luck& luck, float base, float gain, float pan) {
    const int notes = int(luck(2, 7));
    const double each = luck(0.05f, 0.13f), gap = luck(0.02f, 0.07f);
    const float bend = luck(-0.35f, 0.35f), trill = luck.unit() < 0.4f ? luck(18, 40) : 0;
    for (int i = 0; i < notes; ++i) {
        const float hz = base * luck(0.88f, 1.14f);
        double phase = 0;
        out.add(at + i * (each + gap), each, pan, [&](double t) {
            const double u = t / each;
            phase += hz * (1 + bend * u + (trill > 0 ? 0.06 * std::sin(kTau * trill * t) : 0)) / kRate;
            return gain * hump(t, each) * float(std::sin(kTau * phase) + 0.18 * std::sin(2 * kTau * phase));
        });
    }
}

void render(const Effect& e, Track& out) {
    Luck luck(uint64_t(e.seed) * 7919 + 17);
    const float power = float(e.intensity), size = float(e.size);
    const double total = out.seconds();
    const std::string& kind = e.kind;
    const auto wind = [&](float gain, float low, float high, float whistle) {
        Drift gust(luck.next(), 0.35f), detail(luck.next(), 1.7f), tone(luck.next(), 0.6f);
        std::array<Filter, 2> body, thin;
        float g = 0;
        int i = 0;
        out.wide(luck, [&](double, float n, int ear) {
            if (ear == 0) {
                g = gust.next() * 0.7f + detail.next() * 0.3f;
                const float h = tone.next();
                if (i++ % 64 == 0)
                    for (size_t k = 0; k < 2; ++k) body[k].set(low + (high - low) * g, 0.8f), thin[k].set(500 + 900 * h + 300 * g, 14);
            }
            return gain * (0.25f + 1.2f * g * g) * (body[size_t(ear)].lowOf(n) * 1.4f + whistle * g * thin[size_t(ear)].bandOf(n));
        });
    };
    const auto rain = [&](float amount) {
        std::array<Filter, 2> hiss{Filter(1100, 0.6f), Filter(1100, 0.6f)}, top{Filter(7500, 0.6f), Filter(7500, 0.6f)};
        out.wide(luck, [&](double, float n, int ear) { return 0.12f * amount * top[size_t(ear)].lowOf(hiss[size_t(ear)].highOf(n)); });
        const int drops = int(total * (60 + 420 * amount));
        for (int i = 0; i < drops; ++i) {
            const float hz = luck(900, 5200), gain = luck(0.01f, 0.09f) * (0.5f + amount), decay = luck(0.002f, 0.012f);
            double phase = 0;
            out.add(luck.unit() * total, decay * 7, luck(-0.95f, 0.95f), [&](double t) {
                phase += hz * (1 + 9 * t) / kRate;
                return gain * bang(t, 0.0005, decay) * (float(std::sin(kTau * phase)) + 0.5f * luck.noise());
            });
        }
    };
    const auto thunder = [&](double at, float strong) {
        Filter crack(1800, 0.6f);
        for (int i = 0; i < 6; ++i) {
            const double when = at + luck(0, 0.22f);
            const float gain = strong * luck(0.3f, 0.9f);
            out.add(when, 0.2, luck(-0.5f, 0.5f), [&](double t) { return gain * crack.highOf(luck.noise()) * bang(t, 0.001, 0.025); });
        }
        std::array<Filter, 2> roll{Filter(170, 0.6f), Filter(170, 0.6f)};
        Drift churn(luck.next(), 5);
        float c = 0;
        out.wide(luck, [&](double t, float n, int ear) {
            const double s = t - at;
            if (s < 0) return 0.f;
            if (ear == 0) c = churn.next();
            return strong * soft(9 * roll[size_t(ear)].lowOf(n) * (0.2f + 1.3f * c * c) * bang(s, 0.12, 1.7));
        });
    };
    const auto drone = [&](std::initializer_list<float> tones, float gain, float rough, float air) {
        for (const float hz : tones) {
            Drift swell(luck.next(), 0.22f), pitch(luck.next(), 0.3f), beat(luck.next(), 7);
            Filter tone(hz * 5, 0.8f);
            double a = luck.unit(), b = luck.unit();
            out.add(0, total + 1, luck(-0.5f, 0.5f), [&](double) {
                const double f = hz * (1 + 0.012 * (pitch.next() - 0.5));
                a += f / kRate, b += f * 1.0061 / kRate;
                const float v = float((a - std::floor(a)) + (b - std::floor(b)) - 1);
                return gain * (0.35f + 0.9f * swell.next()) * tone.lowOf(soft(v * (1 + 3 * rough))) * (1 - rough * 0.6f * beat.next());
            });
        }
        if (air > 0) wind(air, 120, 700, 0.6f);
    };

    if (kind == "lluvia") rain(0.25f + 0.75f * power);
    else if (kind == "tormenta") {
        rain(0.5f + 0.5f * power), wind(0.35f, 150, 800, 0.3f);
        for (double at = luck(0.5f, 2.5f); at < total; at += luck(5, 11)) thunder(at, 0.35f + 0.5f * power);
    } else if (kind == "trueno") thunder(0.05, 0.6f + 0.5f * power);
    else if (kind == "viento") wind(0.5f + 0.6f * power, 160, 700 + 900 * power, 0.5f + power);
    else if (kind == "olas") {
        std::array<Filter, 2> low, top;
        Drift lengths(luck.next(), 0.11f);
        double wave = 0.3;
        float g = 0, f = 0;
        int i = 0;
        out.wide(luck, [&](double, float n, int ear) {
            if (ear == 0) {
                wave += (0.1 + 0.05 * lengths.next()) / kRate;
                const double u = wave - std::floor(wave);
                g = u < 0.35 ? float(std::pow(u / 0.35, 2.2)) : float(std::exp(-(u - 0.35) * 4.2));
                f = u > 0.33 ? float(std::exp(-(u - 0.33) * 3)) * float(std::min(1.0, (u - 0.33) * 30)) : 0;
                const float rest = float(std::min(1.0, (1 - u) * 4));  // se apaga del todo antes de la siguiente
                g *= rest, f *= rest;
                if (i++ % 64 == 0)
                    for (size_t k = 0; k < 2; ++k) low[k].set(180 + 900 * g, 0.6f), top[k].set(1800 + 1500 * f, 0.6f);
            }
            return (0.5f + 0.5f * power) * (low[size_t(ear)].lowOf(n) * (0.18f + 1.2f * g) + 0.2f * f * top[size_t(ear)].highOf(n));
        });
    } else if (kind == "rio") {
        std::array<Filter, 2> bed{Filter(700, 0.5f), Filter(700, 0.5f)};
        out.wide(luck, [&](double, float n, int ear) { return 0.22f * bed[size_t(ear)].bandOf(n); });
        for (int i = 0; i < int(total * (70 + 90 * power)); ++i) {
            const float hz = luck(350, 1700), gain = luck(0.01f, 0.09f), up = luck(3, 16), decay = luck(0.012f, 0.045f);
            double phase = 0;
            out.add(luck.unit() * total, decay * 5, luck(-0.9f, 0.9f), [&](double t) { return phase += hz * (1 + up * t) / kRate, gain * bang(t, 0.002, decay) * float(std::sin(kTau * phase)); });
        }
    } else if (kind == "fuego") {
        std::array<Filter, 2> roar{Filter(260, 0.6f), Filter(260, 0.6f)};
        Drift lick(luck.next(), 6);
        float g = 0;
        out.wide(luck, [&](double, float n, int ear) {
            if (ear == 0) g = lick.next();
            return (0.3f + 0.5f * power) * roar[size_t(ear)].lowOf(n) * (0.4f + g);
        });
        for (int i = 0; i < int(total * (10 + 34 * power)); ++i) {
            const float hz = luck(900, 6500), gain = std::pow(luck.unit(), 3.f) * 0.9f + 0.03f, decay = luck(0.001f, 0.007f);
            Filter f(hz, 2);
            out.add(luck.unit() * total, decay * 8, luck(-0.6f, 0.6f), [&](double t) { return gain * f.bandOf(luck.noise()) * bang(t, 0.0002, decay); });
        }
    } else if (kind == "calle") {
        std::array<Filter, 2> hum{Filter(170, 0.6f), Filter(170, 0.6f)};
        out.wide(luck, [&](double, float n, int ear) { return 0.5f * hum[size_t(ear)].lowOf(n); });
        for (double at = luck(-3, 1); at < total; at += luck(2.5f, 7) / (0.5 + power)) {
            // Un coche que pasa de un lado a otro.
            const double length = luck(3.5f, 6);
            const float gain = luck(0.12f, 0.35f), side = luck.unit() < 0.5f ? -1.f : 1.f, tone = luck(55, 90);
            Filter tyres(700, 0.6f);
            double phase = 0;
            const auto first = int64_t(at * kRate), count = int64_t(length * kRate);
            for (int64_t i = std::max<int64_t>(0, -first); i < count && first + i < int64_t(out.n); ++i) {
                const float u = float(i) / float(count) * 2 - 1, close = 1 / (1 + 26 * u * u) - 1 / 27.f;
                if (i % 64 == 0) tyres.set(350 + 1500 * close, 0.6f);
                phase += tone * (1 - 0.06f * std::tanh(u * 6)) / float(kRate);
                out.put(size_t(first + i), gain * close * (1.5f * tyres.lowOf(luck.noise()) + 0.35f * soft(3 * float(std::sin(kTau * phase)))), side * u * 0.85f);
            }
        }
    } else if (kind == "pajaros" || kind == "bosque") {
        wind(0.09f, 300, 1500, 0);
        std::array<float, 6> bird{}, side{};
        for (size_t i = 0; i < 6; ++i) bird[i] = luck(2300, 5600), side[i] = luck(-0.9f, 0.9f);
        for (double at = luck(0, 0.6f); at < total; at += luck(0.15f, 1.6f) / (0.5 + power)) {
            const auto who = size_t(luck(0, 5.99f));
            chirp(out, at, luck, bird[who], luck(0.03f, 0.13f), side[who]);
        }
    } else if (kind == "grillos") {
        wind(0.05f, 200, 900, 0);
        for (int c = 0; c < 7; ++c) {
            const float hz = luck(3900, 5100), gain = luck(0.012f, 0.05f), rate = luck(1.6f, 2.7f), pan = luck(-0.9f, 0.9f), shift = luck.unit();
            double phase = 0;
            out.add(0, total + 1, pan, [&](double t) {
                phase += hz / kRate;
                const double u = t * rate + shift, in = (u - std::floor(u)) / 0.42;
                if (in > 1) return 0.f;
                const double pulses = in * 5;
                return gain * hump(pulses - std::floor(pulses), 1) * float(std::sin(kTau * phase));
            });
        }
    } else if (kind == "habitacion") {
        std::array<Filter, 2> air{Filter(210, 0.5f), Filter(210, 0.5f)};
        out.wide(luck, [&](double t, float n, int ear) { return 0.35f * air[size_t(ear)].lowOf(n) + 0.004f * float(std::sin(kTau * 100 * t)); });
    } else if (kind == "gente") {
        // Voces de fondo que no dicen nada: sílabas con los tonos de las vocales.
        static constexpr float kVowels[][2] = {{730, 1190}, {500, 1800}, {300, 2250}, {480, 900}, {330, 760}};
        for (int who = 0; who < 20; ++who) {
            const float base = luck(95, 215), pan = luck(-0.9f, 0.9f), gain = luck(0.03f, 0.1f) * (0.6f + power);
            for (double at = luck(0, 1.5f); at < total;) {
                const int syllables = int(luck(3, 12));
                for (int s = 0; s < syllables && at < total; ++s) {
                    const auto& v = kVowels[size_t(luck(0, 4.99f))];
                    const double length = luck(0.1f, 0.2f);
                    const float hz = base * luck(0.88f, 1.2f);
                    Filter a(v[0], 7), b(v[1], 9);
                    double phase = 0;
                    out.add(at, length, pan, [&](double t) {
                        phase += hz / kRate;
                        const float p = float(phase - std::floor(phase)), x = std::exp(-p * 6) - 0.16f + 0.05f * luck.noise();
                        return gain * hump(t, length) * (a.bandOf(x) + 0.6f * b.bandOf(x));
                    });
                    at += length * 0.9;
                }
                at += luck(0.3f, 1.8f);
            }
        }
        for (double at = luck(0.5f, 2); at < total; at += luck(1.2f, 4)) hit(out, at, "vidrio", 0.35f, luck(0.02f, 0.07f), luck(-0.7f, 0.7f), luck);
    } else if (kind == "apocalipsis") {
        drone({36, 54.3f, 72.6f}, 0.35f, 0.5f, 0.35f);
        for (double at = luck(1, 3); at < total; at += luck(4, 9)) thunder(at, 0.25f * power);
    } else if (kind == "terror") {
        drone({41, 43.7f, 87}, 0.3f, 0.2f, 0.2f);
        for (double at = luck(0.5f, 2); at < total; at += luck(2.5f, 6)) strings(out, at, luck(2, 4), luck(900, 2100), 0.05f * (0.5f + power), luck(-0.8f, 0.8f), 0.8f, 1.2, luck);
    } else if (kind == "nave") drone({48, 96.4f, 144.9f, 193}, 0.24f, 0.15f, 0.12f);
    else if (kind == "motor") {
        const float idle = 24 + 26 * (1 - size);
        Drift slip(luck.next(), 8);
        Filter pipe(260 - 120 * size, 2.5f), body(1200, 0.7f);
        double phase = 0;
        std::array<float, 4> each{};
        for (float& v : each) v = luck(0.75f, 1.1f);
        out.add(0, total + 1, 0, [&](double t) {
            const double u = t / total, rev = idle * (1 + 2.4 * power * (e.seconds > 0 && total < 9 ? std::sin(kPi * std::min(1.0, u)) : 0.35)) * (1 + 0.04 * (slip.next() - 0.5));
            phase += rev / kRate;
            const double p = phase * 2;
            const float x = std::exp(-float(p - std::floor(p)) * 9) * each[size_t(std::floor(p)) % 4];
            const float s = soft(3 * (x - 0.1f + 0.12f * luck.noise() * x));
            return 0.8f * (pipe.bandOf(s) * 1.5f + 0.35f * body.lowOf(s));
        });
    } else if (kind == "explosion") explosion(out, 0.01, 0.6f + 0.6f * power, size, luck);
    else if (kind == "disparo") {
        Filter snap(1500, 0.5f), tail(700, 0.5f);
        out.add(0.005, 0.9, 0, [&](double t) { return 1.5f * soft(3 * power * snap.highOf(luck.noise()) * bang(t, 0.0002, 0.012)) + tail.lowOf(luck.noise()) * 1.4f * bang(t, 0.001, 0.09 + 0.1 * size); });
        double phase = 0;
        out.add(0.005, 0.4, 0, [&](double t) { return phase += (60 + 190 * std::exp(-t * 45)) / kRate, 0.9f * float(std::sin(kTau * phase)) * bang(t, 0.0008, 0.05); });
    } else if (kind == "impacto") {
        double phase = 0;
        const float deep = 62 - 26 * size;
        out.add(0.01, total, 0, [&](double t) { return phase += deep * (1 + 2.2 * std::exp(-t * 22)) / kRate, 1.2f * soft(1.8f * float(std::sin(kTau * phase)) * bang(t, 0.002, 0.5 + 0.9 * size)); });
        hit(out, 0.01, "metal", 0.95f, 0.5f * power, -0.2f, luck), hit(out, 0.013, e.material, 0.8f, power, 0.2f, luck);
        Filter air(2600, 0.6f);
        out.add(0.01, 0.5, 0, [&](double t) { return power * 0.8f * air.lowOf(luck.noise()) * bang(t, 0.001, 0.05); });
    } else if (kind == "susto") {
        const double at = std::min(1.2, total * 0.35);
        whoosh(out, 0, at, 200, 5000, 0.35f, 0.96f, luck);
        for (const float k : {1.f, 1.06f, 1.5f, 2.13f, 2.98f, 4.05f}) strings(out, at, total - at, 185 * k, 0.24f, luck(-0.7f, 0.7f), 1, 0.006, luck);
        double phase = 0;
        out.add(at, 2, 0, [&](double t) { return phase += (40 + 70 * std::exp(-t * 20)) / kRate, soft(2 * float(std::sin(kTau * phase)) * bang(t, 0.002, 0.5)); });
    } else if (kind == "golpe") hit(out, 0.005, e.material, size, 0.5f + 0.7f * power, 0, luck);
    else if (kind == "cristal") {
        hit(out, 0.005, "vidrio", 0.6f, 1, 0, luck);
        Filter crash(4200, 0.6f);
        out.add(0.004, 0.5, 0, [&](double t) { return 0.7f * crash.highOf(luck.noise()) * bang(t, 0.0005, 0.05); });
        for (int i = 0; i < int(40 + 80 * power); ++i) hit(out, 0.03 + std::pow(luck.unit(), 1.7f) * total * 0.6, "vidrio", luck(-0.3f, 0.5f), luck(0.02f, 0.3f), luck(-0.8f, 0.8f), luck);
    } else if (kind == "puerta") {
        const bool metal = e.material == "metal";
        hit(out, 0.02, "metal", 0.15f, 0.25f, 0.1f, luck), hit(out, 0.11, "metal", 0.05f, 0.18f, 0.1f, luck);
        // Bisagra que se queja: roce que se engancha y se suelta.
        const double length = total * 0.42;
        Filter wood(620, 5), high(1450, 7);
        Drift speed(luck.next(), 7);
        double phase = 0;
        out.add(0.22, length, 0, [&](double t) {
            phase += (28 + 75 * speed.next() + 40 * std::sin(kPi * t / length)) / kRate;
            const float x = std::exp(-float(phase - std::floor(phase)) * 14);
            return (0.1f + 0.2f * power) * hump(t, length) * (wood.bandOf(x) + 0.8f * high.bandOf(x));
        });
        hit(out, total * 0.72, metal ? "metal" : "madera", 0.95f, 0.65f + 0.4f * power, 0, luck);
        hit(out, total * 0.72 + 0.03, "metal", 0.1f, 0.22f, 0.1f, luck);
    } else if (kind == "pasos") {
        const double every = 0.62 - 0.3 * power;
        int i = 0;
        for (double at = 0.03; at < total - 0.12; at += every + luck(-0.02f, 0.02f), ++i) step(out, at, e.material, size, luck(0.75f, 1) * (0.45f + 0.5f * power), i % 2 ? 0.08f : -0.08f, luck);
    } else if (kind == "criatura") {
        const float k = std::pow(2.f, (0.5f - size) * 2.2f);
        growl(out, 0.02, total * 0.92, 62 * k, 0.45f + 0.5f * power, {{210 * k, 4, 1.2f}, {540 * k, 5, 0.9f}, {1150 * k, 6, 0.5f}, {2600 * k, 4, 0.22f}}, 0.8f, luck);
        growl(out, 0.06, total * 0.85, 41 * k, 0.9f, {{130 * k, 3, 1.2f}, {390 * k, 4, 0.7f}}, 0.5f, luck);
    } else if (kind == "poder") {
        const double top = total * 0.55;
        for (const float ratio : {1.f, 1.5f, 2.01f, 3.02f, 4.98f}) {
            double phase = 0, mod = 0;
            const float base = 110 * ratio * std::pow(2.f, (0.5f - size));
            out.add(0, total, luck(-0.6f, 0.6f), [&](double t) {
                const double u = std::min(1.0, t / top);
                mod += base * 1.41 / kRate, phase += base * (0.6 + 1.4 * u * u) / kRate;
                const float shape = t < top ? float(u * u) : bang(t - top, 0.001, total * 0.13);
                return 0.24f / std::sqrt(ratio) * shape * float(std::sin(kTau * phase + (1 + 5 * u) * std::sin(kTau * mod))) * float(0.7 + 0.3 * std::sin(kTau * (6 + 22 * u) * t));
            });
        }
        whoosh(out, 0, top, 300, 7000, 0.4f, 0.98f, luck);
        explosion(out, top, 0.4f + 0.4f * power, size * 0.6f, luck);
    } else if (kind == "laser") {
        double phase = 0;
        const float start = 3800 - 2200 * size;
        out.add(0.002, total, 0, [&](double t) {
            phase += (start * std::exp(-t * (9 + 9 * power)) + 90) / kRate;
            const float s = float(std::sin(kTau * phase));
            return 0.8f * bang(t, 0.001, total * 0.25) * soft(2.5f * s + 0.6f * float(std::sin(kTau * phase * 2.01)));
        });
    } else if (kind == "robot") {
        for (double at = 0.01; at < total - 0.1;) {
            const double length = luck(0.05f, 0.2f);
            const float hz = 180 * std::pow(2.f, std::floor(luck(0, 20)) / 6), ratio = std::array{1.f, 2.f, 3.f, 0.5f}[size_t(luck(0, 3.99f))], end = hz * luck(0.7f, 1.6f);
            double phase = 0, mod = 0;
            out.add(at, length, luck(-0.3f, 0.3f), [&](double t) {
                const double f = hz + (end - hz) * t / length;
                phase += f / kRate, mod += f * ratio / kRate;
                return 0.5f * float(std::min(1.0, std::min(t, length - t) * 200) * std::sin(kTau * phase + (1.5 + 2 * power) * std::sin(kTau * mod)));
            });
            at += length + (luck.unit() < 0.25f ? luck(0.05f, 0.2f) : 0.01f);
        }
    } else if (kind == "transicion") whoosh(out, 0, total * 0.95, 180 + 250 * (1 - size), 2500 + 5000 * power, 0.8f, 0.55f, luck);
    else if (kind == "subida") {
        whoosh(out, 0, total, 150, 9000, 0.5f, 0.985f, luck);
        for (const float k : {1.f, 1.007f, 1.5f, 2.f}) {
            double phase = 0;
            Filter tone(1500, 0.7f);
            out.add(0, total * 0.985, luck(-0.5f, 0.5f), [&](double t) {
                const double u = t / total;
                phase += 80 * k * std::pow(2.0, 3 * u) / kRate;
                return 0.3f * float(u * u) * tone.lowOf(float(2 * (phase - std::floor(phase)) - 1));
            });
        }
    } else if (kind == "latido") {
        for (double at = 0.05; at < total - 0.3; at += 1.05 - 0.55 * power)
            for (const auto& [wait, gain, hz] : {std::array{0.0, 1.0, 58.0}, {0.24, 0.7, 72.0}}) {
                double phase = 0;
                out.add(at + wait, 0.3, 0, [&](double t) { return phase += hz * (1 + 0.9 * std::exp(-t * 40)) / kRate, float(gain) * soft(1.8f * float(std::sin(kTau * phase)) * bang(t, 0.006, 0.06)); });
            }
    } else if (kind == "campana") {
        const float base = 520 - 380 * size;
        for (const auto& [r, d, g] : {std::array{0.5f, 1.f, 0.6f}, {1, 0.8f, 1}, {1.19f, 0.6f, 0.7f}, {1.5f, 0.5f, 0.4f}, {2, 0.45f, 0.75f}, {2.74f, 0.3f, 0.4f}, {3.76f, 0.2f, 0.3f}, {5.4f, 0.12f, 0.2f}}) {
            const float hz = base * r * luck(0.998f, 1.002f), decay = d * float(total) * 0.33f, gain = g;
            out.add(0.005, total, 0, [&](double t) { return 0.24f * gain * bang(t, 0.0015, decay) * float(std::sin(kTau * hz * t) * (1 + 0.15 * std::sin(kTau * 2.3 * t))); });
        }
        hit(out, 0.005, "metal", 0.5f, 0.3f, 0, luck);
    } else if (kind == "telefono") {
        for (double at = 0.02; at < total - 0.3; at += 3)
            for (int half = 0; half < 2; ++half)
                out.add(at + half * 0.62, 0.42, 0, [&](double t) { return 0.3f * float(std::min(1.0, std::min(t, 0.42 - t) * 150)) * float(std::sin(kTau * 1318 * t) + std::sin(kTau * 1568 * t)) * float(0.6 + 0.4 * std::sin(kTau * 22 * t)); });
    } else if (kind == "timbre") {
        for (const auto& [at, hz] : {std::pair{0.01, 659.3}, {0.55, 523.3}})
            for (const auto& [r, g] : {std::pair{1.0, 1.f}, {2.76, 0.3f}, {5.4, 0.12f}}) out.add(at, 1.8, 0, [&, tone = hz * r, gain = g](double t) { return 0.45f * gain * bang(t, 0.002, 0.45) * float(std::sin(kTau * tone * t)); });
    } else if (kind == "sirena") {
        double phase = 0;
        out.add(0, total, 0, [&](double t) {
            phase += (620 + 420 * std::sin(kTau * t / (4.2 - 3 * power) - kPi / 2)) / kRate;
            return 0.5f * soft(1.8f * float(std::sin(kTau * phase))) * float(std::min(1.0, std::min(t * 5, (total - t) * 3)));
        });
    } else if (kind == "teclado") {
        for (double at = 0.02; at < total - 0.08; at += luck.unit() < 0.1f ? luck(0.3f, 0.6f) : luck(0.07f, 0.17f)) {
            hit(out, at, "madera", 0.02f, luck(0.12f, 0.24f), luck(-0.2f, 0.2f), luck), hit(out, at + 0.045, "madera", -0.1f, 0.08f, 0, luck);
        }
    } else if (kind == "tela") {
        for (int i = 0; i < 3; ++i) whoosh(out, total * 0.3 * i, total * 0.36, 900, 4200, luck(0.12f, 0.3f), luck(0.3f, 0.6f), luck);
    } else if (kind.starts_with("musica-")) music(out, kind.substr(7), power, luck);
    else throw std::runtime_error("No sé hacer el sonido «" + kind + "»");
}

}  // namespace

const std::vector<Kind>& kinds() {
    static const std::vector<Kind> list = {
        {"musica-triste", "Música triste", "", 24, true}, {"musica-alegre", "Música alegre", "", 24, true}, {"musica-tension", "Música de tensión", "", 24, true},
        {"musica-epica", "Música épica", "", 24, true}, {"musica-misterio", "Música de misterio", "", 24, true}, {"musica-romantica", "Música romántica", "", 24, true},
        {"lluvia", "Lluvia", "lluvia llueve lloviendo", 12, true}, {"tormenta", "Tormenta", "tormenta temporal", 20, true}, {"trueno", "Trueno", "trueno* relampago* rayo", 5, false},
        {"viento", "Viento", "viento brisa vendaval ventisca", 14, true}, {"olas", "Olas del mar", "olas mar oleaje playa oceano", 20, true}, {"rio", "Río o arroyo", "rio arroyo cascada agua fuente", 10, true},
        {"fuego", "Fuego", "fuego hoguera chimenea llamas incendio", 10, true}, {"calle", "Calle con tráfico", "calle trafico ciudad coches avenida", 20, true}, {"pajaros", "Pájaros", "pajaro* aves bosque parque campo jardin", 16, true},
        {"grillos", "Grillos de noche", "grillo* noche cigarra*", 12, true}, {"habitacion", "Silencio de una habitación", "habitacion silencio", 8, true}, {"gente", "Gente hablando de fondo", "gente bar restaurante multitud murmullo* publico", 16, true},
        {"apocalipsis", "Ambiente apocalíptico", "apocalip* ruinas catastrofe", 20, true}, {"terror", "Ambiente de terror", "terror miedo siniestr* tenebros* inquietante", 20, true}, {"nave", "Zumbido de nave o máquina", "nave zumbido maquina* reactor espacial futurista", 12, true},
        {"motor", "Motor", "motor coche camion moto arranca", 6, true}, {"explosion", "Explosión", "explosi* explota estalla estallido bomba detonacion", 4.5, false}, {"disparo", "Disparo", "disparo* tiro tiros pistola balazo escopeta", 1.6, false},
        {"impacto", "Impacto de cine", "impacto boom braam", 3.5, false}, {"susto", "Susto", "susto sobresalto stinger", 3.5, false}, {"golpe", "Golpe", "golpe* choque choca cae caida puñetazo punetazo porrazo", 1, false},
        {"cristal", "Cristal que se rompe", "cristal* vidrio* rompe ventana", 2.2, false}, {"puerta", "Puerta", "puerta porton portazo", 2.2, false}, {"pasos", "Pasos", "pasos pisadas camina* corre*", 3, false},
        {"criatura", "Criatura", "criatura monstruo rugido ruge bestia dragon gruñido grunido zombi*", 2.6, false}, {"poder", "Poder o energía", "poder* energia magia hechizo sobrenatural conjuro", 3, false}, {"laser", "Láser", "laser rayo*", 0.7, false},
        {"robot", "Robot", "robot* androide computadora pitidos", 1.8, false}, {"transicion", "Transición", "transicion* barrido whoosh zas espada", 1.1, false}, {"subida", "Subida de tensión", "subida riser crescendo", 4, false},
        {"latido", "Latidos", "latido* corazon", 5, false}, {"campana", "Campana", "campana* campanada* gong", 6, false}, {"telefono", "Teléfono", "telefono movil llamada", 4, false}, {"timbre", "Timbre", "timbre", 2.4, false},
        {"sirena", "Sirena", "sirena* alarma ambulancia policia", 6, false}, {"teclado", "Teclado", "teclado teclea* escribe", 3, false}, {"tela", "Roce de ropa", "ropa tela roce", 1, false},
    };
    return list;
}

const std::vector<std::pair<std::string, std::string>>& materials() {
    static const std::vector<std::pair<std::string, std::string>> list = {{"madera", "Madera"}, {"piedra", "Piedra o baldosa"}, {"metal", "Metal"}, {"vidrio", "Vidrio"}, {"tela", "Tela o alfombra"}, {"grava", "Grava"}, {"hierba", "Hierba u hojas"}, {"arena", "Arena o nieve"}};
    return list;
}

Sound make(const Effect& effect, std::stop_token stop) {
    const auto& list = kinds();
    const auto kind = std::find_if(list.begin(), list.end(), [&](const Kind& k) { return k.id == effect.kind; });
    if (kind == list.end()) throw std::runtime_error("No sé hacer el sonido «" + effect.kind + "»");
    Effect e = effect;
    e.intensity = std::clamp(e.intensity, 0.0, 1.0), e.size = std::clamp(e.size, 0.0, 1.0), e.distance = std::clamp(e.distance, 0.0, 1.0), e.room = std::clamp(e.room, 0.0, 1.0);
    const bool song = kind->id.starts_with("musica");
    const double seconds = std::clamp(e.seconds > 0 ? e.seconds : kind->seconds, 0.1, 600.0);
    // Lo de fondo se calcula un poco más largo y se funde el final con el principio.
    const size_t fade = kind->ambient && !song ? size_t(std::min(1.5, seconds * 0.25) * kRate) : 0, frames = size_t(seconds * kRate);
    Track t(frames + fade, stop);
    render(e, t);
    const float far = float(e.distance);
    if (far > 0) {
        // Lejos se pierden los agudos y llega más eco que sonido directo.
        Filter a(17000 * std::pow(0.035f, far), 0.6f), b = a;
        for (size_t i = 0; i < t.n; ++i) t.left[i] = a.lowOf(t.left[i]), t.right[i] = b.lowOf(t.right[i]);
    }
    reverb(t, std::min(1.f, float(e.room) * (song ? 0.9f : 0.7f) + far * 0.45f), 0.5f + 3.2f * std::max(float(e.room), far * 0.8f));
    for (size_t i = 0; i < fade; ++i) {
        const float u = float(i) / float(fade), in = std::sqrt(u), out = std::sqrt(1 - u);
        t.left[i] = t.left[i] * in + t.left[frames + i] * out, t.right[i] = t.right[i] * in + t.right[frames + i] * out;
    }
    // Mismo volumen para todos los de su clase: el fondo por su media, lo demás por su pico.
    double power = 0, peak = 1e-9;
    for (size_t i = 0; i < frames; ++i) power += double(t.left[i]) * t.left[i] + double(t.right[i]) * t.right[i], peak = std::max({peak, double(std::abs(t.left[i])), double(std::abs(t.right[i]))});
    const double rms = std::sqrt(power / double(2 * frames)) + 1e-9;
    const double loud = 0.5 + 0.5 * e.intensity, gain = (kind->ambient ? std::min(0.11 / rms, 1.6 / peak) : 0.92 / peak) * loud * (1 - 0.75 * far);
    Sound s;
    s.rate = kRate, s.channels = 2;
    s.samples.resize(frames * 2);
    const size_t closing = kind->ambient && !song ? 0 : std::min(frames / 4, size_t((song ? 2.0 : 0.08) * kRate));
    for (size_t i = 0; i < frames; ++i) {
        const float end = i + closing >= frames ? float(frames - i) / float(closing) : 1.f;
        for (int ear = 0; ear < 2; ++ear) {
            const float v = float(gain) * (ear ? t.right : t.left)[i] * end;
            s.samples[2 * i + size_t(ear)] = std::abs(v) < 0.8f ? v : std::copysign(0.8f + 0.19f * std::tanh((std::abs(v) - 0.8f) / 0.19f), v);
        }
    }
    return s;
}

std::optional<Effect> describe(std::string_view text) {
    const std::string t = words::plain(text);
    using words::hasAny;
    Effect e;
    size_t first = std::string::npos;
    if (hasAny(t, {"musica", "cancion", "banda sonora", "melodia", "tema"})) {
        e.kind = hasAny(t, {"alegre*", "feliz", "divertid*", "comica"}) ? "musica-alegre" : hasAny(t, {"tens*", "suspense", "terror", "miedo", "accion", "persecucion"}) ? "musica-tension"
               : hasAny(t, {"epic*", "heroic*", "aventura*", "batalla", "triunf*"}) ? "musica-epica" : hasAny(t, {"mister*", "intriga", "magic*"}) ? "musica-misterio"
               : hasAny(t, {"romantic*", "amor", "tiern*", "dulce"}) ? "musica-romantica" : "musica-triste";
        e.room = 0.55;
        first = 0;
    } else {
        const auto where = [&](std::string_view word) {
            const bool prefix = word.ends_with('*');
            if (prefix) word.remove_suffix(1);
            for (size_t at = t.find(word); at != std::string::npos; at = t.find(word, at + 1))
                if ((at == 0 || !std::isalnum(uint8_t(t[at - 1]))) && (prefix || at + word.size() >= t.size() || !std::isalnum(uint8_t(t[at + word.size()])))) return at;
            return std::string::npos;
        };
        for (const Kind& k : kinds())
            for (const std::string& w : words::split(k.names))
                if (const size_t at = where(w); at < first) first = at, e.kind = k.id;
    }
    if (first == std::string::npos) return {};
    if (hasAny(t, {"madera", "parque", "tarima"})) e.material = "madera";
    if (hasAny(t, {"piedra", "baldosa*", "marmol", "asfalto", "cemento", "acera"})) e.material = "piedra";
    if (hasAny(t, {"metal", "metalic*", "hierro", "acero"})) e.material = "metal";
    if (hasAny(t, {"alfombra", "moqueta"}) || (hasAny(t, {"tela"}) && e.kind != "tela")) e.material = "tela";
    if (hasAny(t, {"grava", "gravilla"})) e.material = "grava";
    if (hasAny(t, {"hierba", "hojas", "cesped"})) e.material = "hierba";
    if (hasAny(t, {"arena", "nieve"})) e.material = "arena";
    if (hasAny(t, {"fuerte*", "intens*", "violent*", "brutal*", "portazo", "corre*", "corriendo", "rapid*"})) e.intensity = 0.95;
    if (hasAny(t, {"suave*", "flojo", "floja", "leve", "ligera", "ligero", "lent*"})) e.intensity = 0.25;
    if (hasAny(t, {"enorme*", "gigante*", "grande*", "grave*"})) e.size = 0.95;
    if (hasAny(t, {"pequen*", "agud*"})) e.size = 0.12;
    if (hasAny(t, {"lejos", "lejan*", "fondo", "distante*"})) e.distance = 0.65;
    if (hasAny(t, {"eco", "catedral", "cueva", "tunel", "reverberacion"})) e.room = 0.9;
    if (hasAny(t, {"seco", "seca"})) e.room = 0;
    const auto list = words::split(t);
    for (size_t i = 0; i + 1 < list.size(); ++i)
        if (list[i + 1].starts_with("segundo"))
            if (const auto n = words::number(list[i])) e.seconds = *n;
    return e;
}

void saveWav24(const Sound& s, const std::filesystem::path& path) {
    std::string data;
    const auto put = [&](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) data += char(v >> (8 * i) & 255);
    };
    const auto size = uint32_t(s.samples.size() * 3), pad = size & 1;
    data.reserve(size + 45);
    data += "RIFF", put(36 + size + pad, 4), data += "WAVEfmt ", put(16, 4), put(1, 2), put(uint32_t(s.channels), 2), put(uint32_t(s.rate), 4), put(uint32_t(s.rate * s.channels * 3), 4), put(uint32_t(s.channels * 3), 2), put(24, 2);
    data += "data", put(size, 4);
    for (const float v : s.samples) put(uint32_t(int32_t(std::lround(std::clamp(v, -1.f, 1.f) * 8388607.f))), 3);
    if (pad) data += '\0';
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), std::streamsize(data.size()));
    if (!out.flush()) throw std::runtime_error("No se puede escribir el sonido en " + path.string());
}

}  // namespace ff::foley
