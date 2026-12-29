#include "ff/screenplay.h"

#include "words.h"

#include <algorithm>

namespace ff::screenplay {
namespace {

using words::has;
using words::hasAny;

bool upperCase(const std::string& text) {
    bool letters = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = uint8_t(text[i]);
        if (c >= 'a' && c <= 'z') return false;
        if (c == 0xC3 && i + 1 < text.size()) {
            const auto d = uint8_t(text[++i]);
            if (d >= 0xA0 && d != 0xB7) return false;
            letters = true;
        }
        letters |= c >= 'A' && c <= 'Z';
    }
    return letters;
}

/// «ANA MARÍA» → «Ana María».
std::string nameCase(const std::string& text) {
    std::string out;
    bool first = true;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = uint8_t(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {
            auto d = uint8_t(text[++i]);
            if (!first && d < 0xA0) d = uint8_t(d + 0x20);
            out += char(c), out += char(d);
            first = false;
        } else {
            out += first ? char(c) : c < 0x80 ? char(std::tolower(c)) : char(c);
            first = std::isspace(c) || c == '-';
        }
    }
    return out;
}

/// Sin lo que va entre paréntesis, que se devuelve en `inner`.
std::string withoutBrackets(const std::string& text, std::string* inner = nullptr) {
    std::string out, in;
    int depth = 0;
    for (const char c : text) {
        if (c == '(') ++depth;
        else if (c == ')') depth = std::max(0, depth - 1), in += ' ';
        else (depth ? in : out) += c;
    }
    if (inner) *inner = words::trimmed(in);
    std::string clean;
    for (const std::string& w : words::split(out)) clean += (clean.empty() ? "" : " ") + w;
    return clean;
}

bool startsWith(const std::string& text, std::initializer_list<std::string_view> list) {
    return std::any_of(list.begin(), list.end(), [&](std::string_view w) { return text.starts_with(w); });
}

bool heading(const std::string& line, Scene& scene) {
    std::string t = words::plain(line);
    size_t skip = 0;
    while (skip < t.size() && (std::isdigit(uint8_t(t[skip])) || t[skip] == '.' || t[skip] == ' ' || t[skip] == '#')) ++skip;
    const auto list = words::split(std::string_view(t).substr(skip));
    if (list.empty()) return false;
    std::string first = list[0];
    while (!first.empty() && (first.back() == '.' || first.back() == ':' || first.back() == ',')) first.pop_back();
    const bool in = first == "int" || first == "interior", out = first == "ext" || first == "exterior" || first == "int/ext" || first == "int./ext";
    if (!in && !out) return false;
    // «Interior» en mitad de una frase no es un encabezado: se pide punto, mayúsculas o un guion.
    if (first.size() > 4 && list[0].size() == first.size() && !upperCase(line) && line.find(" - ") == std::string::npos) return false;
    scene.inside = in;
    // El resto, en el texto original: las tildes ocupan distinto que en `t`.
    const auto original = words::split(line);
    std::string rest;
    bool started = false;
    for (const std::string& w : original) {
        if (started) rest += (rest.empty() ? "" : " ") + w;
        else if (startsWith(words::plain(w), {"int", "ext"})) started = true;
    }
    size_t dash = std::string::npos, size = 0;
    for (const std::string_view mark : {" - ", " – ", " — "})
        if (const size_t at = rest.rfind(mark); at != std::string::npos && (dash == std::string::npos || at > dash)) dash = at, size = mark.size();
    if (dash != std::string::npos) {
        scene.place = words::trimmed(rest.substr(0, dash)), scene.time = words::trimmed(rest.substr(dash + size));
    } else {
        // «EXT. PARQUE. DÍA»: la hora es la última palabra, si lo es.
        scene.place = words::trimmed(rest);
        auto last = words::split(rest);
        if (last.size() > 1 && hasAny(words::plain(last.back()), {"dia", "noche", "tarde", "manana", "amanecer", "atardecer", "anochecer", "mediodia", "madrugada"})) {
            scene.time = last.back();
            last.pop_back();
            scene.place.clear();
            for (const std::string& w : last) scene.place += (scene.place.empty() ? "" : " ") + w;
        }
    }
    while (!scene.place.empty() && (scene.place.back() == '.' || scene.place.back() == ',')) scene.place.pop_back();
    while (!scene.time.empty() && scene.time.back() == '.') scene.time.pop_back();
    if (scene.place.empty()) scene.place = in ? "SALÓN" : "CALLE";
    return true;
}

bool shotLine(const std::string& t) {
    return startsWith(t, {"plano ", "primer plano", "primerisimo", "gran plano", "travelling", "contrapicado", "picado", "camara ", "detalle de", "panoramica"});
}
bool transitionLine(const std::string& t) {
    return startsWith(t, {"corte a", "corta a", "funde a", "fundido", "encadena", "encadenado", "disolvencia", "a negro", "negro."}) || t == "fin" || t == "fin.";
}

}  // namespace

Script read(std::string_view text) {
    Script script;
    std::vector<std::pair<std::string, std::string>> described;  // nombre y descripción
    const auto lines = words::lines(text);
    const auto known = [&](const std::string& name) {
        const std::string n = words::plain(name);
        return std::find_if(described.begin(), described.end(), [&](const auto& d) { return words::plain(d.first) == n; });
    };
    bool castList = false, titled = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        const int number = int(i) + 1;
        if (line.empty()) continue;
        const std::string t = words::plain(line);
        if (Scene scene; heading(line, scene)) {
            scene.number = number;
            script.scenes.push_back(std::move(scene));
            castList = false;
            continue;
        }
        const size_t colon = line.find(':');
        const std::string before = colon == std::string::npos ? "" : words::trimmed(line.substr(0, colon)), after = colon == std::string::npos ? "" : words::trimmed(line.substr(colon + 1));
        const std::string label = words::plain(before);
        if (label == "titulo") {
            script.title = after, titled = true;
            continue;
        }
        if (startsWith(t, {"personajes", "reparto"}) && words::split(t).size() == 1) {
            castList = true;
            continue;
        }
        if (label == "autor" || label == "guion" || label == "escrito por") continue;
        if (script.scenes.empty() && !before.empty() && words::split(before).size() <= 3 && !after.empty() && label != "musica" && label != "sonido") {
            described.emplace_back(upperCase(before) ? nameCase(before) : before, after);
            continue;
        }
        if (script.scenes.empty() && castList && !upperCase(line)) {
            // «Ana, mujer de 30 años» también vale en la lista.
            if (const size_t comma = line.find(','); comma != std::string::npos && words::split(line.substr(0, comma)).size() <= 3) {
                described.emplace_back(words::trimmed(line.substr(0, comma)), words::trimmed(line.substr(comma + 1)));
                continue;
            }
        }
        if (script.scenes.empty() && !titled && number <= 3 && words::split(line).size() <= 10 && line.back() != '.' && i + 1 < lines.size() && lines[i + 1].empty()) {
            script.title = line, titled = true;
            continue;
        }
        if (script.scenes.empty()) {
            script.scenes.push_back({true, "SALÓN", "DÍA", {}, number});
            script.notes.push_back("El guion no dice dónde ocurre: se ha puesto en un salón de día. Escribe antes un renglón como «INT. COCINA - NOCHE».");
        }
        Scene& scene = script.scenes.back();
        if (label == "musica" || label == "sonido" || label == "efecto") {
            scene.lines.push_back({label == "musica" ? LineType::Music : LineType::Sound, "", "", after, number});
            continue;
        }
        if (transitionLine(t)) {
            scene.lines.push_back({LineType::Transition, "", "", line, number});
            continue;
        }
        if (shotLine(t)) {
            // «PRIMER PLANO DE ANA: sonríe» trae también lo que pasa.
            scene.lines.push_back({LineType::Shot, "", "", colon == std::string::npos ? line : before, number});
            if (!after.empty()) scene.lines.push_back({LineType::Action, "", "", after, number});
            continue;
        }
        std::string how;
        // «ANA: Hola» en un solo renglón.
        if (!before.empty() && !after.empty()) {
            const std::string name = withoutBrackets(before, &how);
            if (words::split(name).size() <= 3 && !name.empty() && (upperCase(name) || known(name) != described.end())) {
                std::string inner;
                const std::string said = withoutBrackets(after, &inner);
                if (!inner.empty()) how += (how.empty() ? "" : ", ") + inner;
                scene.lines.push_back({LineType::Dialogue, upperCase(name) ? nameCase(name) : name, how, said, number});
                continue;
            }
        }
        // El nombre solo, en mayúsculas, y debajo lo que dice.
        const std::string cue = withoutBrackets(line, &how);
        if (!cue.empty() && upperCase(cue) && words::split(cue).size() <= 4 && cue.find_first_of(".!?…") == std::string::npos && i + 1 < lines.size() && !lines[i + 1].empty()) {
            Line said{LineType::Dialogue, nameCase(cue), how, "", number};
            const auto flush = [&] {
                if (!said.text.empty()) scene.lines.push_back(said);
                said.text.clear();
            };
            while (i + 1 < lines.size() && !lines[i + 1].empty()) {
                const std::string& next = lines[++i];
                if (next.front() == '(' && next.back() == ')') {
                    flush();
                    said.how = words::trimmed(next.substr(1, next.size() - 2));
                    said.number = int(i) + 1;
                } else {
                    std::string inner;
                    const std::string clean = withoutBrackets(next, &inner);
                    if (!inner.empty()) said.how += (said.how.empty() ? "" : ", ") + inner;
                    said.text += (said.text.empty() ? "" : " ") + clean;
                }
            }
            flush();
            continue;
        }
        scene.lines.push_back({LineType::Action, "", "", line, number});
    }

    // Quien habla sin estar en la lista también es un personaje. Y «Ana López» y «ANA» son la misma persona.
    const auto resolve = [&](std::string& who) {
        const std::string n = words::plain(who);
        for (const auto& [name, how] : described) {
            const std::string full = words::plain(name);
            if (full == n || words::split(full)[0] == n || words::split(n)[0] == full) {
                who = name;
                return;
            }
        }
        described.emplace_back(who, "");
        script.notes.push_back("«" + who + "» no está en PERSONAJES: su aspecto se ha elegido solo. Para cambiarlo, escribe arriba «" + who + ": mujer de 30 años, pelo corto castaño, camisa azul».");
    };
    for (Scene& scene : script.scenes)
        for (Line& line : scene.lines)
            if (line.type == LineType::Dialogue) resolve(line.who);
    for (const auto& [name, how] : described) script.cast.push_back(create::person(name, how));
    return script;
}

std::string_view sample() {
    return "TÍTULO: La carta\n"
           "\n"
           "PERSONAJES\n"
           "Ana: mujer de 32 años, pelo largo castaño, jersey rojo\n"
           "Luis: hombre de 60 años, pelo gris corto, camisa azul, voz grave\n"
           "\n"
           "INT. SALÓN - ATARDECER\n"
           "\n"
           "Ana está sentada en el sofá. Luis entra por la puerta.\n"
           "\n"
           "ANA\n"
           "(sorprendida)\n"
           "¿Papá? No te esperaba hasta mañana.\n"
           "\n"
           "LUIS\n"
           "(serio)\n"
           "He encontrado la carta. La que tu madre nunca mandó.\n"
           "\n"
           "Ana se levanta y se acerca a Luis.\n"
           "\n"
           "ANA\n"
           "(triste)\n"
           "¿Y qué decía?\n"
           "\n"
           "PRIMER PLANO DE LUIS\n"
           "\n"
           "LUIS\n"
           "(alegre)\n"
           "Que siempre supo que volveríamos a casa.\n"
           "\n"
           "Ana sonríe.\n"
           "\n"
           "FUNDIDO A NEGRO.\n";
}

}  // namespace ff::screenplay
