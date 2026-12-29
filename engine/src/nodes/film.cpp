#include "ff/look.h"
#include "ff/picture.h"
#include "nodes/nodes.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>

namespace ff::nodes {
namespace {

enum class Entry { Cut, Dissolve, Black };

struct Shot {
    double seconds = 0;
    Entry entry = Entry::Cut;
    double from = 0;    ///< Segundo de la entrada con el que empieza.
    double change = 0;  ///< Segundos que dura el cambio desde el plano anterior.
};

/// Un renglón por plano: «4», «3,5 fundido 0,5», «5 negro 1» o «2 corte desde 7».
std::vector<Shot> shotsOf(const CookContext& c, size_t count) {
    std::vector<Shot> shots(count, {c.getFloat("seconds")});
    const std::string& text = c.getString("shots");
    size_t at = 0, line = 0;
    while (at < text.size()) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::vector<std::string> words;
        for (size_t i = at; i < end;) {
            while (i < end && std::isspace(uint8_t(text[i]))) ++i;
            const size_t from = i;
            while (i < end && !std::isspace(uint8_t(text[i]))) ++i;
            if (i > from) words.push_back(text.substr(from, i - from));
        }
        at = end + 1;
        if (words.empty()) continue;
        ++line;
        const auto wrong = [&](const std::string& why) { throw CookError("Plano " + std::to_string(line) + ": " + why); };
        const auto number = [&](std::string word) {
            std::replace(word.begin(), word.end(), ',', '.');
            double value = 0;
            const auto [stop, error] = std::from_chars(word.data(), word.data() + word.size(), value);
            if (error != std::errc() || stop != word.data() + word.size() || !(value >= 0 && value <= 36000)) wrong("«" + word + "» no es una duración en segundos");
            return value;
        };
        Shot shot{number(words[0])};
        if (shot.seconds <= 0) wrong("tiene que durar algo");
        if (words.size() > 2 && words[words.size() - 2] == "desde") {
            shot.from = number(words.back());
            words.resize(words.size() - 2);
        }
        if (words.size() > 1) {
            if (words[1] == "fundido") shot.entry = Entry::Dissolve;
            else if (words[1] == "negro") shot.entry = Entry::Black;
            else if (words[1] != "corte") wrong("detrás de la duración va «corte», «fundido» o «negro»");
            if (shot.entry != Entry::Cut) shot.change = words.size() > 2 ? number(words[2]) : 0.5;
        }
        if (line <= count) shots[line - 1] = shot;
    }
    return shots;
}

struct Placed {
    InputSpan span;
    Entry entry;
    int change;  ///< En fotogramas.
};

std::vector<Placed> placed(const CookContext& c, size_t count) {
    const double fps = 1 / c.frameSeconds();
    std::vector<Placed> out;
    double time = 0;
    double previous = 0;
    for (const Shot& shot : shotsOf(c, count)) {
        // Un fundido no puede durar más que los planos que une.
        const double change = out.empty() && shot.entry == Entry::Dissolve ? 0 : std::min({shot.change, shot.seconds, out.empty() ? shot.change : previous});
        const double from = shot.entry == Entry::Dissolve ? time - change : time;
        const int start = int(std::lround(from * fps)) + 1, end = int(std::lround((from + shot.seconds) * fps)) + 1;
        out.push_back({{out.size(), start, std::max(1, end - start), int(std::lround(shot.from * fps)) + 1}, shot.entry, int(std::lround(change * fps))});
        time = from + shot.seconds;
        previous = shot.seconds;
    }
    return out;
}

/// Cuánta luz tiene el plano al pasar por negro: baja en la primera mitad del cambio y sube en la segunda.
float light(const std::vector<Placed>& shots, size_t i, int frame) {
    float out = 1;
    const auto ramp = [](int done, int half) { return half <= 0 ? 1.f : std::clamp((float(done) + 0.5f) / float(half), 0.f, 1.f); };
    if (shots[i].entry == Entry::Black) out = std::min(out, ramp(frame - shots[i].span.start, i == 0 ? shots[i].change : shots[i].change / 2));
    if (i + 1 < shots.size() && shots[i + 1].entry == Entry::Black)
        out = std::min(out, ramp(shots[i].span.start + shots[i].span.length - 1 - frame, shots[i + 1].change / 2));
    return out;
}

void dim(Geometry& g, float amount) {
    if (amount >= 1) return;
    if (g.picture) {
        auto p = std::make_shared<Picture>(*g.picture);
        for (Vec4& v : p->color) v.head<3>() *= amount;
        g.picture = std::move(p);
        return;
    }
    SceneSettings scene = SceneSettings::of(g);
    scene.fade *= amount;
    scene.store(g);
}

Geometry play(CookContext& c) {
    if (c.inputCount() == 0) throw CookError("Conecta los planos en orden");
    const auto shots = placed(c, c.inputCount());
    std::vector<size_t> now;
    for (size_t i = 0; i < shots.size(); ++i)
        if (c.frame() >= shots[i].span.start && c.frame() < shots[i].span.start + shots[i].span.length) now.push_back(i);
    if (now.empty()) {
        c.warn("La película dura " + std::to_string(shots.back().span.start + shots.back().span.length - 1) + " fotogramas: a partir de ahí queda en negro");
        Geometry g;
        SceneSettings scene;
        scene.fade = 0;
        scene.store(g);
        return g;
    }
    const size_t in = now.back();
    if (now.size() == 1) {
        Geometry g = c.input(in);
        dim(g, light(shots, in, c.frame()));
        return g;
    }
    // Fundido entre el plano que se va y el que llega.
    const size_t out = now[now.size() - 2];
    const float t = std::clamp((float(c.frame() - shots[in].span.start) + 0.5f) / float(std::max(1, shots[in].change)), 0.f, 1.f);
    const auto &a = c.input(out).picture, &b = c.input(in).picture;
    if (a && b && a->width == b->width && a->height == b->height) {
        auto p = std::make_shared<Picture>(*b);
        for (size_t i = 0; i < p->color.size(); ++i) p->color[i] = a->color[i] * (1 - t) + b->color[i] * t;
        Geometry g;
        g.picture = std::move(p);
        return g;
    }
    Geometry g = c.input(t < 0.5f ? out : in);
    dim(g, std::abs(2 * t - 1));
    return g;
}

}  // namespace

void registerFilm(Registry& registry) {
    registry.add({.id = "film", .label = "Película", .category = category::cinema,
                  .description = "Pone varios planos uno detrás de otro, en el orden en que se conectan. Cada plano empieza en su fotograma 1, así que se puede preparar por separado, y solo se calcula el que se está viendo.",
                  .inputs = {{"Planos"}},
                  .variadic = true,
                  .params = {ParamSpec::text("shots", "Duración de cada plano", "")
                                 .tip("Un renglón por plano, en segundos. Detrás se puede poner «fundido 0,5» para mezclarlo con el anterior o «negro 1» para pasar por negro. Con «desde 7» al final, el plano empieza en el segundo 7 de lo que está conectado: así una misma escena se ve desde varias cámaras. Los planos en 3D se funden pasando por negro; para mezclarlos, conviértelos antes en imagen."),
                             ParamSpec::real("seconds", "Los que no lo digan duran (s)", 4, 0.5, 20).limits(0.04, 36000)},
                  .cook = play, .usesTime = [](const ParamMap&) { return true; },
                  .spans = [](const CookContext& c, size_t count) {
                      std::vector<InputSpan> out;
                      for (const Placed& p : placed(c, count)) out.push_back(p.span);
                      return out;
                  }});
}

}  // namespace ff::nodes
