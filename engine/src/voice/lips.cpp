#include "voice/lips.h"

#include "ff/voice.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace ff {
namespace {

using Shape = std::array<float, Mouth::Count>;
using View = std::u32string_view;

constexpr float kAhead = 0.045f;  ///< La boca se prepara antes de que se oiga el sonido.

bool any(char32_t c, View set) { return set.find(c) != View::npos; }

/// Cuánto manda un sonido sobre sus vecinos: las vocales y las consonantes que se ven, más.
float strength(char32_t c) {
    if (c == U' ') return 1.2f;
    if (any(c, U"aeiou")) return 1;
    if (any(c, U"wʊ")) return 0.9f;
    if (any(c, U"jɪʃʧ")) return 0.7f;
    if (any(c, U"szθʝɲ")) return 0.5f;
    if (any(c, U"pbmf")) return 0.08f;  // de cerrar se encargan aparte; la mandíbula ya va hacia la vocal
    return 0.3f;
}

/// De 0 a 1: dentro del tramo, 1; por fuera baja en `fade` segundos.
float inside(float t, float start, float end, float fade) {
    const float out = std::max({start - t, t - end, 0.f});
    const float x = std::clamp(1 - out / fade, 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

}  // namespace

const Shape& voice::shapeOf(char32_t c) {
    //                a      e,i    o      u      p,b,m  f,v    l,n,t,d
    static const std::map<char32_t, Shape> all{
        {U'a', {0.95f, 0.15f, 0, 0, 0, 0, 0}},       {U'e', {0.42f, 0.62f, 0, 0, 0, 0, 0}},     {U'i', {0.12f, 0.95f, 0, 0, 0, 0, 0}},     {U'o', {0.35f, 0, 0.9f, 0.1f, 0, 0, 0}},
        {U'u', {0.08f, 0, 0.25f, 0.95f, 0, 0, 0}},   {U'j', {0.12f, 0.75f, 0, 0, 0, 0, 0.1f}},  {U'ɪ', {0.15f, 0.8f, 0, 0, 0, 0, 0}},      {U'w', {0.05f, 0, 0.2f, 0.95f, 0, 0, 0}},
        {U'ʊ', {0.1f, 0, 0.4f, 0.8f, 0, 0, 0}},      {U'p', {0, 0, 0, 0, 1, 0, 0}},             {U'b', {0, 0, 0, 0, 1, 0, 0}},             {U'm', {0, 0, 0, 0, 1, 0, 0}},
        {U'β', {0.05f, 0, 0, 0, 0.8f, 0, 0}},        {U'f', {0.05f, 0.1f, 0, 0, 0, 1, 0}},      {U't', {0.15f, 0.15f, 0, 0, 0, 0, 0.8f}},  {U'd', {0.18f, 0.15f, 0, 0, 0, 0, 0.8f}},
        {U'ð', {0.25f, 0.12f, 0, 0, 0, 0, 0.75f}},   {U'n', {0.2f, 0.15f, 0, 0, 0, 0, 0.8f}},   {U'l', {0.28f, 0.15f, 0, 0, 0, 0, 0.9f}},  {U'ɾ', {0.25f, 0.12f, 0, 0, 0, 0, 0.75f}},
        {U'r', {0.22f, 0.1f, 0, 0.12f, 0, 0, 0.85f}}, {U's', {0.08f, 0.45f, 0, 0, 0, 0, 0.3f}}, {U'θ', {0.16f, 0.2f, 0, 0, 0, 0, 0.95f}},  {U'ʃ', {0.12f, 0, 0.2f, 0.6f, 0, 0, 0.25f}},
        {U'ʧ', {0.1f, 0, 0.2f, 0.55f, 0, 0, 0.45f}}, {U'ʝ', {0.15f, 0.5f, 0, 0, 0, 0, 0.45f}},  {U'ʎ', {0.18f, 0.45f, 0, 0, 0, 0, 0.6f}},  {U'ɲ', {0.12f, 0.45f, 0, 0, 0, 0, 0.55f}},
        {U'k', {0.28f, 0.15f, 0, 0, 0, 0, 0}},       {U'ɡ', {0.28f, 0.12f, 0, 0, 0, 0, 0}},     {U'ɣ', {0.32f, 0.12f, 0, 0, 0, 0, 0}},     {U'x', {0.32f, 0.12f, 0, 0, 0, 0, 0}},
        {U'ŋ', {0.25f, 0.12f, 0, 0, 0, 0, 0.1f}}};
    static const Shape rest{};
    const auto it = all.find(c);
    return it == all.end() ? rest : it->second;
}

Mouth mouthAt(const Speech& speech, double seconds) {
    Mouth m;
    if (seconds < -0.1 || seconds > speech.seconds + 0.1) return m;
    const auto t = float(seconds);
    const auto level = [&](float at) {
        if (speech.loud.empty() || at < 0) return 0.f;
        const float x = at * 100;
        const size_t i = size_t(x), last = speech.loud.size() - 1;
        if (i > last) return 0.f;
        return speech.loud[i] + (speech.loud[std::min(i + 1, last)] - speech.loud[i]) * (x - float(i));
    };
    // La fuerza va más despacio que la voz: mueve la cabeza y las cejas, no los labios.
    float sum = 0, weight = 0;
    for (int k = -6; k <= 6; ++k) {
        const float w = std::exp(-float(k * k) / 12);
        sum += level(t + float(k) * 0.02f) * w;
        weight += w;
    }
    m.loud = sum / weight;

    if (speech.phones.empty()) {
        if (speech.shapes.empty() || t < 0) return m;
        const size_t i = std::min(size_t(t * 100), speech.shapes.size() - 1);
        m.amount = speech.shapes[i].amount;
        m.talking = m.loud > 0.08f;
        return m;
    }

    const float now = t + kAhead;
    // Cada sonido tira de la boca hacia su forma, más cuanto más cerca está.
    const auto& phones = speech.phones;
    const auto here = std::partition_point(phones.begin(), phones.end(), [&](const Speech::Phone& p) { return p.end < now - 0.25f; });
    Shape blend{};
    float total = 1e-4f, closed = 0, teeth = 0;
    for (auto p = here; p != phones.end() && p->start < now + 0.25f; ++p) {
        const float middle = (p->start + p->end) / 2, half = (p->end - p->start) / 2;
        const float away = std::max(0.f, std::abs(now - middle) - half * 0.55f) / 0.042f;
        // Un silencio corto entre palabras no llega a cerrar la boca.
        const float w = strength(p->sound) * std::exp(-away * away / 2) * (p->sound == U' ' ? std::min(1.f, half / 0.09f) : 1.f);
        const Shape& shape = voice::shapeOf(p->sound);
        const float size = any(p->sound, U"aeiou") && !p->stressed ? 0.82f : 1.f;
        for (size_t c = 0; c < Mouth::Count; ++c) blend[c] += shape[c] * size * w;
        total += w;
        // Lo que se cierra tiene que verse cerrado, por rápido que se hable.
        if (any(p->sound, U"pbm")) {
            // Al menos tres centésimas a cada lado: si no, a 24 fotogramas por segundo no se vería.
            const float held = std::max(half, 0.033f);
            closed = std::max(closed, inside(now, middle - held, middle + held, 0.05f));
        }
        if (p->sound == U'β') closed = std::max(closed, 0.8f * inside(now, p->start, p->end, 0.045f));
        if (p->sound == U'f') teeth = std::max(teeth, inside(now, p->start, p->end, 0.05f));
    }
    if (total < 0.01f) return m;
    // Quien habla más fuerte abre más la boca.
    const float effort = 0.78f + 0.3f * m.loud;
    for (size_t c = 0; c < Mouth::Count; ++c) m.amount[c] = std::clamp(blend[c] / total * effort, 0.f, 1.f);
    const float free = 1 - std::max(closed, 0.85f * teeth);
    for (const auto c : {Mouth::Open, Mouth::Wide, Mouth::Round, Mouth::Pucker, Mouth::Tongue}) m.amount[c] *= c == Mouth::Open ? free : 0.35f + 0.65f * free;
    m.amount[Mouth::Closed] = closed;
    m.amount[Mouth::TeethLip] = teeth * (1 - closed);
    if (closed > 0.99f) m.amount[Mouth::Open] = 0;
    const auto now2 = std::partition_point(phones.begin(), phones.end(), [&](const Speech::Phone& p) { return p.end <= t; });
    m.talking = now2 != phones.end() && t >= now2->start - 0.02f && (now2->sound != U' ' || now2->end - now2->start < 0.25f);
    return m;
}

}  // namespace ff
