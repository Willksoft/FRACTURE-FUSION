#include "ff/create.h"

#include "words.h"

#include <algorithm>
#include <cmath>

namespace ff::create {
namespace {

using words::has;
using words::hasAny;

/// Reparte el texto en trozos separados por comas o puntos.
std::vector<std::string> phrases(const std::string& text) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < text.size(); ++i) {
        const bool decimal = text[i] == ',' && i > 0 && i + 1 < text.size() && std::isdigit(uint8_t(text[i - 1])) && std::isdigit(uint8_t(text[i + 1]));
        if ((text[i] == ',' && !decimal) || text[i] == '.' || text[i] == ';') out.emplace_back();
        else out.back() += text[i];
    }
    return out;
}

/// Color que sigue a alguna de esas palabras: «chaqueta de cuero negra» → negro.
std::optional<Vec3> colorAfter(const std::string& phrase, std::initializer_list<std::string_view> things) {
    const auto list = words::split(phrase);
    for (size_t i = 0; i < list.size(); ++i)
        if (std::any_of(things.begin(), things.end(), [&](std::string_view t) { return has(list[i], t); }))
            for (size_t k = i + 1; k < std::min(i + 6, list.size()); ++k) {
                if (list[k] == "y" || list[k] == "con") break;
                if (const auto c = words::color(list[k])) {
                    if (k + 1 < list.size() && (list[k + 1] == "claro" || list[k + 1] == "clara")) return Vec3(*c * 0.6f + Vec3::Constant(0.36f));
                    if (k + 1 < list.size() && (list[k + 1] == "oscuro" || list[k + 1] == "oscura")) return Vec3(*c * 0.45f);
                    return c;
                }
            }
    return {};
}

uint32_t hashOf(std::string_view text) {
    uint32_t h = 2166136261u;
    for (const char c : text) h = (h ^ uint8_t(c)) * 16777619u;
    return h;
}

/// La opción cuyo nombre comparte más palabras con la descripción.
std::string closest(const ParamSpec& spec, const std::string& text, const std::vector<std::string>& extra, const std::function<bool(const std::string&)>& allowed) {
    std::string best;
    double bestScore = 0;
    for (const auto& [id, label] : spec.choices) {
        const std::string name = words::plain(id + " " + label);
        if (!allowed(name)) continue;
        double score = best.empty() ? 1e-6 : 0;
        for (const std::string& w : words::split(name)) {
            if (w.size() < 3) continue;
            std::string stem = w.substr(0, std::max<size_t>(4, w.size() - 2));
            stem.erase(std::remove_if(stem.begin(), stem.end(), [](char ch) { return !std::isalnum(uint8_t(ch)) && uint8_t(ch) < 0x80; }), stem.end());
            if (stem.size() >= 3 && has(text, stem + "*")) score += 1;
        }
        for (size_t i = 0; i < extra.size(); ++i)
            if (has(name, extra[i] + "*")) score += 0.1 / double(i + 1);
        if (score > bestScore) bestScore = score, best = id;
    }
    return best;
}

}  // namespace

Person person(std::string_view name, std::string_view description) {
    Person p;
    p.name = std::string(name);
    p.words = words::plain(description);
    const std::string& t = p.words;
    const uint32_t luck = hashOf(words::plain(name) + "|" + t);
    p.seed = int(luck % 9973) + 1;

    const std::string first = words::plain(name.substr(0, name.find(' ')));
    const bool man = hasAny(t, {"hombre", "chico", "nino", "senor", "abuelo", "anciano", "padre", "hijo", "joven alto", "varon", "bebe varon", "rey", "medico", "policia hombre", "el"});
    const bool woman = hasAny(t, {"mujer", "chica", "nina", "senora", "abuela", "anciana", "madre", "hija", "reina", "medica", "doctora", "ella"});
    if (man != woman) p.sex = man ? "male" : "female";
    else {
        // Sin más datos, por la terminación del nombre del personaje. Se cambia escribiendo «hombre» o «mujer».
        static constexpr std::string_view kHers[] = {"carmen", "raquel", "isabel", "beatriz", "ines", "pilar", "belen", "mercedes", "dolores", "soledad", "consuelo", "irene", "luz", "abigail", "noemi", "ruth", "esther", "miriam", "mar", "leonor", "madre", "mama"};
        static constexpr std::string_view kHis[] = {"luca", "borja", "elias", "matias", "tobias", "jeremias", "nicolas", "lucas", "tomas", "joshua", "papa", "guardia", "policia", "garcia"};
        const bool his = std::find(std::begin(kHis), std::end(kHis), first) != std::end(kHis);
        const bool hers = std::find(std::begin(kHers), std::end(kHers), first) != std::end(kHers);
        p.sex = hers || (!his && first.ends_with('a')) || first.empty() ? "female" : "male";
    }
    const bool female = p.sex == "female";

    p.age = 28 + luck / 7 % 14;
    if (hasAny(t, {"bebe"})) p.age = 5;
    if (hasAny(t, {"nino", "nina"})) p.age = 9;
    if (hasAny(t, {"adolescente"})) p.age = 15;
    if (hasAny(t, {"joven", "chico", "chica"})) p.age = 22;
    if (hasAny(t, {"madur*", "mediana edad"})) p.age = 50;
    if (hasAny(t, {"mayor", "abuel*"})) p.age = 68;
    if (hasAny(t, {"ancian*", "viej*"})) p.age = 78;
    const auto list = words::split(t);
    for (size_t i = 0; i < list.size(); ++i)
        if (const auto n = words::number(list[i].substr(0, list[i].find_first_not_of("0123456789"))); n && *n >= 1 && *n <= 110) {
            const bool years = i + 1 < list.size() && list[i + 1].starts_with("ano");
            const bool alone = phrases(t).size() > 1 && std::any_of(phrases(t).begin(), phrases(t).end(), [&](const std::string&) { return false; });
            bool whole = alone;
            for (const std::string& f : phrases(t)) whole |= words::trimmed(f) == words::trimmed(list[i].substr(0, list[i].find_first_not_of("0123456789")));
            if (years || whole) p.age = std::clamp(*n, 5.0, 90.0);
        }

    p.height = female ? 1.64 : 1.76;
    if (p.age < 18) p.height = std::min(p.height, 1.09 + (p.age - 5) * 0.058);
    else p.height += (double(luck / 101 % 100) / 100 - 0.5) * 0.08;
    if (hasAny(t, {"alto", "alta"}) && !hasAny(t, {"tacon alto"})) p.height += 0.1;
    if (hasAny(t, {"bajo", "baja", "bajit*"})) p.height -= 0.1;
    for (size_t i = 0; i < list.size(); ++i)
        if (const auto n = words::number(list[i]); n && *n > 0.5 && *n < 2.3 && list[i].find_first_of(",.") != std::string::npos) p.height = *n;

    if (hasAny(t, {"delgad*", "flac*", "fin*"})) p.weight = 0.32;
    if (hasAny(t, {"gordit*", "rellen*", "corpulent*", "robust*"})) p.weight = 0.7;
    if (hasAny(t, {"gord*", "obes*"})) p.weight = 0.88;
    if (hasAny(t, {"musculos*", "fuerte", "atletic*", "cachas"})) p.muscle = 0.85;
    if (hasAny(t, {"debil", "enclenque"})) p.muscle = 0.2;

    if (hasAny(t, {"african*", "afro*", "subsaharian*"})) p.ancestry = "african", p.skin = 0.82;
    else if (hasAny(t, {"asiatic*", "chin*", "japones*", "corean*"})) p.ancestry = "asian", p.skin = 0.3;
    else if (hasAny(t, {"latin*", "mestiz*", "mulat*", "caribe*", "indigena", "arabe", "indi*"})) p.ancestry = "mixed", p.skin = 0.5;
    if (hasAny(t, {"moren*", "piel oscura", "tez oscura"}) && !hasAny(t, {"pelo moreno", "cabello moreno"})) p.skin = std::max(p.skin, 0.58);
    if (hasAny(t, {"piel negra", "negro de piel", "piel muy oscura"})) p.skin = 0.9, p.ancestry = "african";
    if (hasAny(t, {"palid*", "piel clara", "piel blanca", "pelirroj*"})) p.skin = 0.1;

    for (const std::string& f : phrases(t)) {
        if (hasAny(f, {"pelo", "cabello", "melena", "barba", "trenza*", "rizos"}) && !p.hairColor) p.hairColor = colorAfter(f, {"pelo", "cabello", "melena", "trenza*", "rizos"});
        if (has(f, "ojos")) p.eyes = colorAfter(f, {"ojos"});
        if (!p.top) p.top = colorAfter(f, {"camis*", "chaqueta", "abrigo", "jersey", "sueter", "blusa", "vestido", "traje", "americana", "cazadora", "sudadera", "chaleco", "uniforme", "bata", "gabardina", "polo", "ropa", "viste", "vestid*"});
        if (!p.bottom) p.bottom = colorAfter(f, {"pantalon*", "falda", "vaquer*", "tejan*", "shorts"});
    }
    if (has(t, "traje") && p.top && !p.bottom) p.bottom = p.top;
    if (hasAny(t, {"vaquer*", "tejan*"}) && !p.bottom) p.bottom = Vec3(0.13f, 0.2f, 0.33f);
    if (hasAny(t, {"rubi*"})) p.hairColor = Vec3(0.72f, 0.53f, 0.3f);
    if (hasAny(t, {"pelirroj*"})) p.hairColor = Vec3(0.5f, 0.17f, 0.07f);
    if (hasAny(t, {"castan*"})) p.hairColor = Vec3(0.24f, 0.14f, 0.08f);
    if (hasAny(t, {"canos*", "canas", "pelo gris"})) p.hairColor = Vec3(0.6f, 0.6f, 0.6f);
    if (!p.hairColor) {
        static const Vec3 kHair[] = {{0.06f, 0.045f, 0.035f}, {0.13f, 0.075f, 0.045f}, {0.22f, 0.13f, 0.075f}, {0.34f, 0.21f, 0.12f}};
        p.hairColor = p.age >= 72 ? Vec3(0.8f, 0.8f, 0.79f) : p.age >= 58 ? Vec3(0.5f, 0.49f, 0.48f) : kHair[luck / 13 % (p.ancestry == "caucasian" ? 4 : 2)];
    }
    if (!p.top) {
        static const Vec3 kTops[] = {{0.1f, 0.2f, 0.33f}, {0.42f, 0.1f, 0.1f}, {0.2f, 0.29f, 0.2f}, {0.62f, 0.57f, 0.48f}, {0.17f, 0.17f, 0.19f}, {0.5f, 0.33f, 0.14f}, {0.66f, 0.66f, 0.68f}};
        p.top = kTops[luck / 17 % 7];
    }
    if (!p.bottom) {
        static const Vec3 kBottoms[] = {{0.1f, 0.14f, 0.23f}, {0.07f, 0.07f, 0.08f}, {0.27f, 0.23f, 0.18f}, {0.2f, 0.21f, 0.23f}};
        p.bottom = kBottoms[luck / 19 % 4];
    }

    // La voz cambia con la edad; con pocas voces, el tono las distingue.
    p.pitch = double(luck / 23 % 5) - 2;
    p.pitch *= 0.6;
    if (p.age < 13) p.pitch = female ? 3 : 4;
    if (p.age > 65) p.pitch -= 1, p.speed = 0.92;
    if (has(t, "voz grave") || has(t, "voz profunda")) p.pitch -= 2.5;
    if (has(t, "voz aguda") || has(t, "voz fina")) p.pitch += 2.5;
    if (has(t, "habla rapido")) p.speed = 1.18;
    if (has(t, "habla despacio") || has(t, "habla lento")) p.speed = 0.85;
    return p;
}

ParamMap look(const Person& p, const NodeType& human) {
    ParamMap out{{"sex", p.sex}, {"age", p.age}, {"weight", p.weight}, {"muscle", p.muscle}, {"height", p.height}, {"ancestry", p.ancestry}, {"seed", p.seed}, {"skin", p.skin}};
    if (p.hairColor) out["hair_color"] = *p.hairColor;
    if (p.eyes) out["eyes"] = *p.eyes;
    if (p.top) out["top_color"] = *p.top;
    if (p.bottom) out["bottom_color"] = *p.bottom;
    const bool female = p.sex == "female", bald = hasAny(p.words, {"calv*", "sin pelo", "rapad*"});
    // Lo que diga que es de mujer no se le pone a un hombre, ni al revés, si no se pide.
    const auto fits = [&](const std::string& name) { return !(female ? hasAny(name, {"male", "hombre", "masculin*"}) : hasAny(name, {"female", "mujer", "femenin*", "falda", "vestido"})); };
    if (const ParamSpec* hair = human.findParam("hair")) {
        const std::string id = bald ? "none" : closest(*hair, p.words, female ? std::vector<std::string>{"long", "larg", "bob", "melena"} : std::vector<std::string>{"short", "cort"},
                                                       [&](const std::string& name) { return !has(name, "none") && fits(name); });
        if (!id.empty()) out["hair"] = id;
    }
    if (const ParamSpec* outfit = human.findParam("outfit")) {
        const std::string id = closest(*outfit, p.words, {"casual", "informal", "camis"}, [&](const std::string& name) { return !has(name, "none") && fits(name); });
        if (!id.empty()) out["outfit"] = id;
    }
    for (auto it = out.begin(); it != out.end();) it = human.findParam(it->first) ? std::next(it) : out.erase(it);
    return out;
}

ParamMap voice(const Person& p, const NodeType& type) {
    ParamMap out{{"who", p.name}, {"pitch", p.pitch}, {"speed", p.speed}};
    if (const ParamSpec* spec = type.findParam("voice")) {
        const bool female = p.sex == "female";
        std::vector<std::string> own;
        for (const auto& [id, label] : spec->choices) {
            if (!p.voice.empty() && id == p.voice) own = {id};
            const std::string name = words::plain(label);
            // Los identificadores de las voces en español empiezan por «ef» (ella) o «em» (él).
            if (own.size() != 1 || own[0] != p.voice || p.voice.empty())
                if (id.starts_with(female ? "ef" : "em") || (hasAny(name, {"espan*"}) && hasAny(name, {female ? "mujer" : "hombre", female ? "femenina" : "masculina"}))) own.push_back(id);
        }
        if (!own.empty()) out["voice"] = own[size_t(p.seed) % own.size()];
    }
    return out;
}

}  // namespace ff::create
