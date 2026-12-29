#include "ff/assistant.h"

#include "ff/cooker.h"
#include "ff/screenplay.h"
#include "create/join.h"
#include "words.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ff::assistant {
namespace {

using Json = nlohmann::json;

std::string number(double v) {
    char text[40];
    std::snprintf(text, sizeof text, "%.4g", v);
    return text;
}

std::string shown(const ParamValue& value) {
    if (const auto* b = std::get_if<bool>(&value)) return *b ? "true" : "false";
    if (const auto* i = std::get_if<int>(&value)) return std::to_string(*i);
    if (const auto* d = std::get_if<double>(&value)) return number(*d);
    if (const auto* v = std::get_if<Vec3>(&value)) return "[" + number(v->x()) + "," + number(v->y()) + "," + number(v->z()) + "]";
    if (const auto* s = std::get_if<std::string>(&value)) return Json(*s).dump(-1, ' ', false, Json::error_handler_t::replace);
    return "";
}

/// El valor que toca, a partir de lo que escriba la IA: número, texto, lista o sí/no.
ParamValue valueFor(const ParamSpec& spec, const Json& j) {
    const auto bad = [&]() -> std::runtime_error { return std::runtime_error("«" + spec.name + "» no admite " + j.dump()); };
    const auto real = [&](const Json& v) {
        if (v.is_number()) return v.get<double>();
        if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
        if (v.is_string())
            if (const auto n = words::number(words::trimmed(v.get<std::string>()))) return *n;
        throw bad();
    };
    const ParamValue& now = spec.defaultValue;
    if (std::holds_alternative<bool>(now)) {
        if (j.is_boolean()) return j.get<bool>();
        const std::string t = j.is_string() ? words::plain(j.get<std::string>()) : "";
        if (words::hasAny(t, {"si", "true", "verdadero"})) return true;
        if (words::hasAny(t, {"no", "false", "falso"})) return false;
        return real(j) != 0;
    }
    const auto within = [&](double v) { return std::isfinite(v) ? std::clamp(v, spec.hardMin, spec.hardMax) : throw bad(); };
    if (std::holds_alternative<int>(now)) return int(std::lround(std::clamp(within(real(j)), -2e9, 2e9)));
    if (std::holds_alternative<double>(now)) return within(real(j));
    if (std::holds_alternative<Vec3>(now)) {
        Json list = j;
        if (j.is_string()) {
            const std::string text = j.get<std::string>();
            if (const auto c = words::color(words::plain(text))) return *c;
            list = Json::parse(text, nullptr, false);
            if (!list.is_array()) {
                list = Json::array();
                for (const std::string& w : words::split(text)) list.push_back(w);
            }
        }
        if (!list.is_array() || list.size() != 3) throw bad();
        Vec3 v;
        for (size_t i = 0; i < 3; ++i) v[Eigen::Index(i)] = float(within(real(list[i])));
        return v;
    }
    if (std::holds_alternative<std::string>(now)) {
        const std::string text = j.is_string() ? j.get<std::string>() : j.dump();
        if (spec.choices.empty()) return text;
        for (const auto& [id, label] : spec.choices)
            if (id == text || words::plain(label) == words::plain(text)) return id;
        std::string options;
        for (const auto& [id, label] : spec.choices) options += (options.empty() ? "" : ", ") + id;
        throw std::runtime_error("«" + spec.name + "» solo puede ser: " + options);
    }
    throw bad();
}

NodeId named(const Graph& g, const std::string& name) {
    if (const Node* n = g.findByName(name)) return n->id;
    // Los nombres no llevan espacios, pero quien los escribe no tiene por qué saberlo.
    const auto spaced = [](std::string text) {
        std::replace(text.begin(), text.end(), '_', ' ');
        return words::plain(text);
    };
    const std::string wanted = spaced(name);
    const Node* found = nullptr;
    for (const auto& [id, n] : g.nodes())
        if (spaced(n.name) == wanted) return id;
        else if (!wanted.empty() && spaced(n.name).find(wanted) != std::string::npos) found = found ? found : &n;
    if (!found) throw std::runtime_error("No hay ningún nodo llamado «" + name + "»");
    return found->id;
}

/// Saca el JSON de una respuesta que puede traer texto o marcas alrededor.
Json parsed(std::string_view text) {
    const size_t from = text.find_first_of("[{"), to = text.find_last_of("]}");
    if (from != std::string_view::npos && to != std::string_view::npos && to > from) {
        Json j = Json::parse(text.substr(from, to - from + 1), nullptr, false);
        if (!j.is_discarded()) return j;
    }
    throw std::runtime_error("La respuesta no es JSON válido");
}

constexpr const char* kEditRules = R"(Cambias escenas 3D hechas con nodos. Te doy la escena y lo que pide la persona. Respondes con JSON: {"cambios":[...]}.

Cada cambio es uno de estos:
{"accion":"poner","nodo":"Nombre","dato":"parametro","valor":...}   número, texto, true/false o [x,y,z]
{"accion":"clave","nodo":"Nombre","dato":"parametro","fotograma":24,"valor":...}   para animar
{"accion":"crear","texto":"una taza azul"}   personas (con edad, pelo, ropa y «que diga ...»), muebles, objetos o sonidos conocidos
{"accion":"objeto","nombre":"Trofeo","piezas":"cilindro 0 0 0 0.05 0.02 madera\n...","sitio":[x,y,z]}   algo nuevo hecho con piezas
{"accion":"efecto","nodo":"Nombre","texto":"que arda"}   efectos listos sobre un personaje u objeto: que arda, que eche humo, que explote, que se rompa, que se desintegre, aura de energía azul, chispas, holograma, de oro, de metal, de hielo, de cristal, de piedra. En «fotograma», cuándo empieza
{"accion":"nodo","texto":"tipo","nombre":"Nombre nuevo","nodo":"Va detrás de este"}   añade cualquier nodo; con «nodo» vacío queda suelto
{"accion":"unir","texto":"Nodo que entrega","nodo":"Nodo que recibe","valor":0}   conecta; el valor es el número de la entrada, desde 0
{"accion":"ver","nodo":"Nombre"}   elige qué nodo se ve
{"accion":"quitar","nodo":"Nombre"}

Todos los campos van siempre: los que no uses, en "" o null.
Medidas en metros, Y hacia arriba, ángulos en grados, colores [r,g,b] de 0 a 1. Se actúa cerca de X=0, Z=0 y la cámara mira desde +Z.
Las personas actúan con el dato «acting», un renglón por orden: «segundo orden». Órdenes: de pie, sentado, anda X Y Z (o varios puntos seguidos, para rodear los muebles), corre X Y Z, mira X Y Z, mira al frente, gira GRADOS (desde donde mira; positivo, a su izquierda), saluda, señala X Y Z, asiente, niega, se encoge de hombros, piensa, brazos cruzados, habla en SEGUNDOS (lo que dure la frase), alegre, triste, enfadado, asustado, sorprendido, serio. Al cambiarlo, escribe todas las órdenes, también las que ya había.
De noche: en los nodos de tipo scene, sun 0.35, sky 0.12, sky_color [0.28,0.42,0.75], exposure 1.6. De día: sun 6, sky 2.4, exposure 0.9.
Usa solo nodos y datos que estén en la escena o que acabes de añadir. Haz solo lo que se pide, con los menos cambios posibles.)";

constexpr const char* kEditShape = R"({"type":"object","additionalProperties":false,"required":["cambios"],"properties":{"cambios":{"type":"array","items":{"type":"object","additionalProperties":false,
"required":["accion","nodo","dato","fotograma","valor","texto","nombre","piezas","sitio"],"properties":{"accion":{"type":"string","enum":["poner","clave","crear","objeto","efecto","nodo","unir","ver","quitar"]},
"nodo":{"type":["string","null"]},"dato":{"type":["string","null"]},"fotograma":{"type":["integer","null"]},"valor":{"anyOf":[{"type":"number"},{"type":"string"},{"type":"boolean"},{"type":"null"},{"type":"array","items":{"type":"number"}}]},
"texto":{"type":["string","null"]},"nombre":{"type":["string","null"]},"piezas":{"type":["string","null"]},"sitio":{"anyOf":[{"type":"null"},{"type":"array","items":{"type":"number"}}]}}}}}})";

std::string textIn(const Json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}

/// Quita marcas que algunos modelos ponen aunque se les pida que no.
std::string cleaned(const std::string& text) {
    std::string out;
    for (std::string line : words::lines(text)) {
        if (line.starts_with("```")) continue;
        for (size_t at; (at = line.find("**")) != std::string::npos;) line.erase(at, 2);
        while (line.starts_with('#')) line.erase(0, 1);
        if (line == "---") continue;
        out += words::trimmed(line) + "\n";
    }
    while (out.starts_with('\n')) out.erase(0, 1);
    while (out.ends_with("\n\n")) out.pop_back();
    return out;
}

/// El fallo de las piezas, o vacío si se pueden calcular.
std::string problemWith(const std::string& parts, float* tall = nullptr) {
    Graph g;
    const NodeId id = g.addNode("object");
    g.setParam(id, "parts", parts);
    const CookResult r = Cooker().cook(g, id);
    const auto& report = r.reports.at(id);
    if (!report.message.empty()) return report.message;
    if (!r.geometry || r.geometry->pointCount() == 0) return "No hay ninguna pieza";
    const auto box = r.geometry->bounds();
    if ((box.max - box.min).maxCoeff() > 60) return "El objeto mide más de 60 metros: las medidas van en metros, no en centímetros";
    if (tall) *tall = box.max.y();
    return "";
}

}  // namespace

std::string describe(const Graph& graph) {
    std::string out;
    for (const auto& [id, node] : graph.nodes()) {
        const NodeType& type = graph.typeOf(node);
        out += "- " + node.name + " (" + node.type + ")";
        if (id == graph.displayNode()) out += " [es lo que se ve]";
        out += ":";
        for (const ParamSpec& p : type.params) {
            const auto it = node.params.find(p.name);
            if (it == node.params.end()) continue;
            // Solo lo que alguien ha cambiado, y lo que casi siempre se quiere tocar.
            const bool usual = p.name == "position" || p.name == "turn" || p.name == "color" || p.name == "size" || p.name == "camera" || p.name == "target" || p.name == "fov" || p.name == "sun" || p.name == "sky" || p.name == "exposure" || p.name == "acting" || p.name == "volume" || p.name == "start";
            if (it->second == p.defaultValue && !usual) continue;
            std::string value = shown(it->second);
            if (value.size() > 600) value = value.substr(0, 597) + "...";
            out += " " + p.name + "=" + value;
            if (node.keys.count(p.name)) out += " (animado)";
        }
        std::string from;
        for (const NodeId input : node.inputs)
            if (const Node* n = graph.find(input)) from += (from.empty() ? "" : ", ") + n->name;
        if (!from.empty()) out += " <- " + from;
        out += "\n";
    }
    return out + "Fotogramas: 1 a " + std::to_string(graph.timeline().last) + ", " + std::to_string(graph.timeline().fps) + " por segundo\n";
}

std::string nodeGuide(std::string_view search, bool brief) {
    const auto asked = words::split(words::plain(search));
    std::string out;
    for (const auto& type : Registry::builtin().types()) {
        if (type->id == "python") continue;
        std::string all = words::plain(type->id + " " + type->label + " " + type->category + " " + type->description);
        for (const ParamSpec& p : type->params) all += " " + words::plain(p.label);
        // Vale cualquier palabra larga, por su principio: «quemar» encuentra «quemado».
        bool fits = asked.empty();
        for (const std::string& w : asked)
            if (type->id == w || (w.size() > 3 && all.find(w.substr(0, std::max<size_t>(4, w.size() - 2))) != std::string::npos)) fits = true;
        if (!fits) continue;
        out += type->id + " — " + type->label;
        if (!brief) out += ". " + type->description;
        for (size_t i = 0; i < type->inputs.size(); ++i) out += (i ? ", " : brief ? " (" : "\n  entradas: ") + std::to_string(i) + " " + type->inputs[i].label + (type->inputs[i].optional && !brief ? " (opcional)" : "");
        if (brief && !type->inputs.empty()) out += ")";
        out += "\n";
        if (brief) continue;
        for (const ParamSpec& p : type->params) {
            out += "  " + p.name + " = " + shown(p.defaultValue) + "  " + p.label;
            if (!p.choices.empty()) {
                out += ":";
                for (const auto& [id, label] : p.choices) out += " " + id;
            }
            out += "\n";
        }
    }
    return out;
}

std::vector<std::string> apply(Graph& graph, std::string_view changes, const std::filesystem::path& folder) {
    const Json j = parsed(changes);
    const Json list = j.is_array() ? j : j.value("cambios", Json::array());
    if (!list.is_array()) throw std::runtime_error("Falta la lista «cambios»");
    Graph g = graph;
    std::vector<std::string> done;
    for (const Json& c : list) {
        if (!c.is_object()) throw std::runtime_error("Cada cambio tiene que ser un objeto");
        const std::string action = textIn(c, "accion");
        if (action == "poner" || action == "clave") {
            const NodeId id = named(g, textIn(c, "nodo"));
            const Node& node = *g.find(id);
            // Un texto que se ejecuta como programa solo lo escribe la persona.
            if (node.type == "python") throw std::runtime_error("La IA no puede cambiar el código de «" + node.name + "»");
            const std::string name = textIn(c, "dato"), label = node.name;
            const ParamSpec* spec = g.typeOf(node).findParam(name);
            if (!spec) throw std::runtime_error("El nodo «" + label + "» no tiene el dato «" + name + "»");
            if (spec->type == ParamType::FileOpen || spec->type == ParamType::FileSave) throw std::runtime_error("Los archivos los elige la persona, no la IA");
            const ParamValue value = valueFor(*spec, c.value("valor", Json()));
            if (action == "poner") {
                for (auto keys = g.find(id)->keys.find(name); keys != g.find(id)->keys.end(); keys = g.find(id)->keys.find(name)) g.removeKey(id, name, keys->second.front().frame);
                g.setParam(id, name, value);
                done.push_back(label + ": " + spec->label + " = " + shown(value));
            } else {
                if (!Graph::canAnimate(spec->type)) throw std::runtime_error("«" + name + "» no se puede animar");
                const auto frame = c.find("fotograma");
                if (frame == c.end() || !frame->is_number_integer() || frame->get<int64_t>() < 1 || frame->get<int64_t>() > 10'000'000) throw std::runtime_error("Falta el fotograma de la clave");
                g.setKey(id, name, frame->get<int>(), value);
                done.push_back(label + ": " + spec->label + " = " + shown(value) + " en el fotograma " + std::to_string(frame->get<int>()));
            }
        } else if (action == "crear") {
            const std::string text = textIn(c, "texto");
            const auto made = create::add(g, text);
            if (made.empty()) throw std::runtime_error("No se sabe crear «" + text + "»: usa «objeto» con piezas");
            done.push_back("Creado: " + text);
        } else if (action == "objeto") {
            const std::string parts = textIn(c, "piezas"), name = textIn(c, "nombre").empty() ? "Objeto" : textIn(c, "nombre");
            if (const std::string wrong = problemWith(parts); !wrong.empty()) throw std::runtime_error("Las piezas de «" + name + "» no valen. " + wrong);
            const NodeId made = create::add(g, {name, "object", {{"parts", parts}}});
            if (const auto at = c.find("sitio"); at != c.end() && at->is_array()) g.setParam(made, "position", valueFor(*g.typeOf(*g.find(made)).findParam("position"), *at));
            done.push_back("Creado: " + name);
        } else if (action == "efecto") {
            const std::string text = textIn(c, "texto"), who = textIn(c, "nodo");
            const NodeId id = who.empty() ? create::subject(g, text) : create::subject(g, g.find(named(g, who))->name);
            if (id == kNoNode) throw std::runtime_error("No hay nada en 3D a lo que ponerle el efecto");
            const std::string label = g.find(id)->name;
            const auto frame = c.find("fotograma");
            const int start = frame != c.end() && frame->is_number_integer() ? int(std::clamp<int64_t>(frame->get<int64_t>(), 1, 1'000'000)) : 1;
            if (create::effect(g, id, text, folder, start).empty()) {
                std::string known;
                for (const auto& e : create::effects()) known += (known.empty() ? "" : "; ") + e;
                throw std::runtime_error("No se conoce el efecto «" + text + "». Hay: " + known);
            }
            done.push_back(label + ": " + text);
        } else if (action == "nodo") {
            const std::string kind = textIn(c, "texto"), name = textIn(c, "nombre"), behind = textIn(c, "nodo");
            const NodeType* type = g.registry().find(kind);
            if (!type) throw std::runtime_error("No existe el tipo de nodo «" + kind + "»");
            if (kind == "python") throw std::runtime_error("La IA no puede añadir código que se ejecute");
            const NodeId from = behind.empty() ? kNoNode : named(g, behind);
            if (from != kNoNode && type->inputs.empty()) throw std::runtime_error("«" + kind + "» no tiene entradas: añádelo suelto y únelo después");
            float x = 0, y = 0;
            for (const auto& [id, n] : g.nodes()) x = std::max(x, n.x + 200);
            if (from != kNoNode) x = g.find(from)->x + 60, y = g.find(from)->y + 90;
            const NodeId id = g.addNode(kind, x, y);
            if (!name.empty()) g.setName(id, name);
            if (from != kNoNode) {
                create::insertAfter(g, from, id, {});
                if (!g.connect(from, id, 0)) throw std::runtime_error("No se puede poner «" + kind + "» detrás de «" + behind + "»");
            } else if (g.displayNode() == kNoNode) g.setDisplayNode(id);
            done.push_back("Añadido: " + g.find(id)->name + " (" + kind + ")");
        } else if (action == "unir") {
            const NodeId from = named(g, textIn(c, "texto")), to = named(g, textIn(c, "nodo"));
            const Json slot = c.value("valor", Json());
            const int64_t at = slot.is_number_integer() ? slot.get<int64_t>() : 0;
            if (at < 0 || at > 1000 || !g.connect(from, to, size_t(at))) throw std::runtime_error("No se puede unir «" + g.find(from)->name + "» a la entrada " + std::to_string(at) + " de «" + g.find(to)->name + "»");
            done.push_back(g.find(from)->name + " → " + g.find(to)->name);
        } else if (action == "ver") {
            const NodeId id = named(g, textIn(c, "nodo"));
            g.setDisplayNode(id);
            done.push_back("Se ve: " + g.find(id)->name);
        } else if (action == "quitar") {
            const NodeId id = named(g, textIn(c, "nodo"));
            const Node& node = *g.find(id);
            done.push_back("Quitado: " + node.name);
            // Lo que venía detrás sigue unido a lo que había delante.
            const NodeId before = node.inputs.empty() ? kNoNode : node.inputs[0];
            const bool through = node.type != "merge" && node.type != "human" && node.type != "film";
            std::vector<std::pair<NodeId, size_t>> after;
            for (const auto& [other, n] : g.nodes())
                for (size_t i = 0; i < n.inputs.size(); ++i)
                    if (n.inputs[i] == id) after.emplace_back(other, i);
            const bool shownNode = g.displayNode() == id;
            g.removeNode(id);
            if (before != kNoNode && through)
                for (const auto& [other, slot] : after) g.connect(before, other, slot);
            if (shownNode && before != kNoNode) g.setDisplayNode(before);
        } else
            throw std::runtime_error("No existe la acción «" + action + "»");
    }
    graph = std::move(g);
    return done;
}

std::vector<std::string> edit(const Settings& settings, Graph& graph, const std::string& request, std::stop_token stop, const std::filesystem::path& folder) {
    Question q;
    q.rules = std::string(kEditRules) + (settings.service == Service::Local ? "" : "\n\nTipos de nodo, con el número de sus entradas:\n" + nodeGuide({}, true)) + "\n\nPara «piezas»:\n" + std::string(pieceRules());
    q.schema = kEditShape;
    const std::string start = "ESCENA\n" + describe(graph) + "\nPETICIÓN\n" + request;
    q.text = start;
    for (int attempt = 0;; ++attempt) {
        const std::string answer = ask(settings, q, stop);
        try {
            const auto done = assistant::apply(graph, answer, folder);
            if (done.empty()) throw std::runtime_error("La IA no ha propuesto ningún cambio. Prueba a decirlo de otra manera");
            return done;
        } catch (const std::exception& problem) {
            if (attempt == 2) throw std::runtime_error(std::string("La IA no ha acertado con los cambios y no se ha tocado nada. ") + problem.what());
            q.text = start + "\n\nTu respuesta anterior fue:\n" + answer + "\n\nNo se ha podido aplicar: " + problem.what() + "\nEscribe la respuesta entera otra vez, corregida.";
        }
    }
}

std::string writeScript(const Settings& settings, const std::string& idea, const std::string& current, std::stop_token stop) {
    Question q;
    q.rules = std::string(scriptRules()) + "\n\nEJEMPLO\n" + std::string(screenplay::sample());
    q.text = current.empty() ? "Escribe un guion sobre esta idea: " + idea : "Este es el guion:\n\n" + current + "\n\nCámbialo así y devuélvelo entero: " + idea;
    for (int attempt = 0;; ++attempt) {
        const std::string text = cleaned(ask(settings, q, stop));
        const auto script = screenplay::read(text);
        size_t said = 0;
        for (const auto& s : script.scenes) said += s.lines.size();
        if (said > 0) return text;
        if (attempt == 1) throw std::runtime_error("La IA no ha escrito un guion. Prueba a contar la idea de otra manera");
    }
}

create::Object model(const Settings& settings, const std::string& description, const std::filesystem::path& picture, std::stop_token stop) {
    Question q;
    q.rules = std::string(pieceRules()) + "\n\nResponde solo con las piezas, sin explicaciones.";
    q.picture = picture;
    const std::string start = (picture.empty() ? "Modela: " : "Modela lo que se ve en la imagen, con sus proporciones y colores. Mide en la imagen antes de escribir cada pieza: ") + description;
    q.text = start;
    for (int attempt = 0;; ++attempt) {
        std::string parts;
        // Solo cuentan los renglones que empiezan por una pieza.
        for (const std::string& line : words::lines(cleaned(ask(settings, q, stop)))) {
            const auto first = words::split(words::plain(line));
            if (!first.empty() && words::hasAny(first[0], {"caja", "cojin", "cilindro", "cono", "esfera", "torno", "tubo"})) parts += line + "\n";
        }
        const std::string wrong = parts.empty() ? "No hay ninguna pieza" : problemWith(parts);
        if (wrong.empty()) return {description, "object", {{"parts", parts}}};
        if (attempt == 2) throw std::runtime_error("La IA no ha conseguido modelar «" + description + "». " + wrong);
        q.text = start + "\n\nTu respuesta anterior fue:\n" + parts + "\nTiene este fallo: " + wrong + "\nEscribe todas las piezas otra vez, corregidas.";
    }
}

}  // namespace ff::assistant
