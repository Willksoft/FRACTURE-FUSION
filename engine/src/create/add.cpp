#include "ff/create.h"

#include "ff/foley.h"
#include "join.h"
#include "words.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace ff::create {
namespace {

using words::has;
using words::hasAny;

constexpr std::initializer_list<std::string_view> kPeople = {"mujer", "hombre", "chica", "chico", "nina", "nino", "senora", "senor", "anciana", "anciano", "abuela", "abuelo", "joven", "persona", "personaje", "policia", "medico", "medica", "doctora", "doctor", "adolescente", "madre", "padre"};

std::string joined(const std::vector<std::string>& list, size_t from, size_t to) {
    std::string out;
    for (size_t i = from; i < std::min(to, list.size()); ++i) out += (out.empty() ? "" : " ") + list[i];
    return out;
}

bool small(const std::string& kind) { return hasAny(kind, {"taza", "plato", "vaso", "copa", "botella", "jarron", "florero", "libro", "carta", "telefono", "movil", "ordenador", "portatil", "vela", "farol", "reloj", "lampara de mesa", "manzana", "llave", "pistola"}); }

struct Item {
    bool person = false;
    std::string text, says;
};

/// Quita del principio lo que no nombra nada: «crea una», «y ponme también un».
std::string withoutOrders(const std::string& text) {
    auto list = words::split(text);
    size_t i = 0;
    while (i < list.size() && hasAny(words::plain(list[i]), {"crea", "creame", "haz", "hazme", "pon", "ponme", "ponle", "anade", "quiero", "dame", "genera", "agrega", "mete", "una", "un", "unos", "unas", "el", "la", "los", "las", "y", "tambien", "otra", "otro", "con", "a", "por", "favor"})) ++i;
    return joined(list, i, list.size());
}

}  // namespace

std::optional<Object> sound(std::string_view description, bool music) {
    const std::string text = words::trimmed(description), t = words::plain(text);
    Object out;
    out.name = text;
    for (const std::string_view ending : {".wav", ".mp3", ".flac", ".ogg"})
        if (t.ends_with(ending)) {
            out.type = "sound";
            out.params = {{"file", text}};
            if (music) out.params["loop"] = true, out.params["fade_out"] = 2.0, out.params["volume"] = 0.35;
            return out;
        }
    const auto e = foley::describe(music && !has(t, "musica") ? "música " + text : text);
    if (!e) return {};
    out.type = "foley";
    out.params = {{"kind", e->kind}, {"material", e->material}, {"seconds", e->seconds}, {"intensity", e->intensity}, {"size", e->size}, {"distance", e->distance}, {"room", e->room}, {"seed", e->seed}};
    if (e->kind.starts_with("musica")) out.params["volume"] = music ? 0.35 : 0.8, out.params["fade_out"] = 2.0;
    return out;
}

Place scenePlace(const Graph& graph) {
    Place at{.shown = graph.displayNode(), .top = graph.displayNode()};
    while (at.shown != kNoNode) {
        const Node& n = *graph.find(at.shown);
        if (n.type.starts_with("image_") && n.type != "image_relief") {
            // De una composición se pasa a la escena que se renderiza en ella, si hay alguna.
            NodeId render = kNoNode;
            for (const NodeId id : graph.upstream(at.shown))
                if (graph.find(id)->type == "image_render") render = id;
            if (render == kNoNode) return {.seen = false};
            at.top = graph.find(render)->inputs[0];
            at.shown = at.top, at.below = render;
            continue;
        }
        if (n.type != "scene" && n.type != "film" && n.type != "foley" && n.type != "sound") break;
        at.below = at.shown;
        at.shown = n.inputs.empty() ? kNoNode : n.inputs[0];
    }
    at.seen = at.below == kNoNode;
    return at;
}

void joinScene(Graph& graph, const Place& place, const std::vector<NodeId>& solid, float x, std::vector<NodeId>& made) {
    const NodeId shown = place.shown;
    NodeId join = shown;
    if (shown == kNoNode || graph.find(shown)->type != "merge") {
        join = shown == kNoNode && solid.size() == 1 ? solid[0] : graph.addNode("merge", x, 260);
        if (join != solid[0]) {
            made.push_back(join);
            size_t k = 0;
            if (shown != kNoNode) graph.connect(shown, join, k++);
            for (const NodeId id : solid) graph.connect(id, join, k++);
        }
        if (place.below != kNoNode) graph.connect(join, place.below, place.slot);
        else if (place.seen) graph.setDisplayNode(join);
    } else {
        size_t k = graph.find(join)->inputs.size();
        while (k > 0 && graph.find(join)->inputs[k - 1] == kNoNode) --k;
        for (const NodeId id : solid) graph.connect(id, join, k++);
    }
}

void insertAfter(Graph& graph, NodeId before, NodeId after, const std::vector<NodeId>& keep) {
    std::vector<std::pair<NodeId, size_t>> users;
    for (const auto& [id, n] : graph.nodes())
        for (size_t i = 0; i < n.inputs.size(); ++i)
            if (n.inputs[i] == before && id != after && std::find(keep.begin(), keep.end(), id) == keep.end()) users.emplace_back(id, i);
    for (const auto& [id, i] : users) graph.connect(after, id, i);
    if (graph.displayNode() == before) graph.setDisplayNode(after);
}

std::vector<NodeId> add(Graph& graph, std::string_view request) {
    const Registry& registry = graph.registry();
    // Lo que va entre comillas es lo que dice la última persona nombrada.
    std::vector<Item> items;
    std::string rest(request);
    std::vector<std::pair<std::string, size_t>> quotes;
    for (const auto& [open, close] : {std::pair<std::string_view, std::string_view>{"«", "»"}, {"“", "”"}, {"\"", "\""}})
        for (size_t at; (at = rest.find(open)) != std::string::npos;) {
            const size_t end = rest.find(close, at + open.size());
            if (end == std::string::npos) break;
            quotes.emplace_back(rest.substr(at + open.size(), end - at - open.size()), at);
            rest.replace(at, end + close.size() - at, " @" + std::to_string(quotes.size() - 1) + " ");
        }
    // Se parte por comas y por «y», y cada trozo empieza algo nuevo solo si nombra algo.
    std::vector<std::string> pieces(1);
    for (const std::string& w : words::split(rest)) {
        const std::string p = words::plain(w);
        if (p == "y" || p == "junto" || p == "ademas") {
            pieces.emplace_back();
            continue;
        }
        pieces.back() += (pieces.back().empty() ? "" : " ") + w;
        if (w.back() == ',' || w.back() == '.' || w.back() == ';') {
            pieces.back().pop_back();
            pieces.emplace_back();
        }
    }
    for (std::string piece : pieces) {
        for (size_t q = 0; q < quotes.size(); ++q)
            if (const std::string mark = "@" + std::to_string(q); piece.find(mark) != std::string::npos) {
                piece.erase(piece.find(mark), mark.size());
                const auto who = std::find_if(items.rbegin(), items.rend(), [](const Item& i) { return i.person; });
                const std::string clean = withoutOrders(piece);
                if (hasAny(words::plain(joined(words::split(clean), 0, 2)), kPeople)) items.push_back({true, clean, quotes[q].first});
                else if (who != items.rend()) who->says += (who->says.empty() ? "" : " ") + quotes[q].first;
                piece.clear();
                break;
            }
        const std::string clean = withoutOrders(piece);
        if (clean.empty()) continue;
        const std::string start = joined(words::split(clean), 0, 2), t = words::plain(start);
        if (hasAny(t, kPeople)) items.push_back({true, clean, ""});
        else if (object(start) || (has(t, "sonido*") && sound(clean)) || has(words::split(t)[0], "musica")) items.push_back({false, clean, ""});
        else if (!items.empty()) items.back().text += ", " + clean;
    }
    if (items.empty()) return {};

    const Place scenery = scenePlace(graph);
    std::vector<NodeId> made, solid, heard;
    float x = 0;
    for (const auto& [id, node] : graph.nodes()) x = std::max(x, node.x + 200);
    const auto put = [&](const std::string& type, const std::string& name, const ParamMap& params, float y) {
        const NodeType* known = registry.find(type);
        if (!known) return kNoNode;
        const NodeId id = graph.addNode(type, x, y);
        graph.setName(id, name.size() > 40 ? type == "object" ? "Objeto" : known->label : name);
        for (const auto& [key, value] : params)
            if (known->findParam(key)) graph.setParam(id, key, value);
        made.push_back(id);
        return id;
    };
    // Lo pequeño va encima de la primera mesa que se pida.
    float top = 0, tableX = 0, place = 0;
    int people = 0, onTable = 0;
    for (const Item& item : items)
        if (item.person) ++people;
    int person_ = 0, thing = 0;
    for (const Item& item : items) {
        if (item.person) {
            const std::string t = words::plain(item.text);
            std::string name;
            const auto list = words::split(item.text);
            for (size_t i = 0; i + 1 < list.size(); ++i)
                if (has(words::plain(list[i]), "llamad*") || (words::plain(list[i]) == "llama" && i > 0)) name = list[i + 1];
            while (!name.empty() && name.back() == ',') name.pop_back();
            const Person p = person(name, item.text);
            NodeId voiceNode = kNoNode;
            if (!item.says.empty() && registry.find("voice")) {
                ParamMap v = voice(p, *registry.find("voice"));
                v["text"] = item.says, v["start"] = 0.5;
                voiceNode = put("voice", name.empty() ? "Voz" : "Voz de " + name, v, 0);
            }
            if (!registry.find("human")) continue;
            ParamMap look = create::look(p, *registry.find("human"));
            look["position"] = Vec3((float(person_++) - float(people - 1) / 2) * 1.1f, 0, 0);
            std::string acting = hasAny(t, {"sentad*"}) ? "0 sentado\n" : "0 de pie\n";
            for (const auto& [word, order] : {std::pair{"saluda*", "0.5 saluda"}, {"sonri*", "0 alegre 0.8"}, {"feliz", "0 alegre 0.8"}, {"content*", "0 alegre 0.8"}, {"trist*", "0 triste 0.8"}, {"enfadad*", "0 enfadado 0.8"}, {"asustad*", "0 asustado 0.8"}, {"camina*", "0.5 anda 0 0 3"}, {"anda", "0.5 anda 0 0 3"}, {"andando", "0.5 anda 0 0 3"}, {"brazos cruzados", "0 brazos cruzados"}, {"pensativ*", "0.5 piensa"}})
                if (has(t, word)) acting += std::string(order) + "\n";
            look["acting"] = acting;
            const NodeId id = put("human", name.empty() ? "Persona" : name, look, 100);
            if (voiceNode != kNoNode) graph.connect(voiceNode, id, 0);
            solid.push_back(id);
        } else if (const auto o = object(item.text)) {
            ParamMap params = o->params;
            const std::string kind = words::plain(item.text);
            const auto furniture = params.find("kind");
            if (o->type == "furniture") {
                const auto& k = std::get<std::string>(furniture->second);
                const float here = place;
                if (top == 0 && (k == "table" || k == "coffee_table" || k == "desk")) top = k == "table" ? 0.75f : k == "desk" ? 0.74f : 0.4f, tableX = here;
            }
            if (small(kind) && top > 0) params["position"] = Vec3(tableX + float(onTable % 3 - 1) * 0.25f, top, (people ? 1.f : 0.f) + float(onTable / 3) * 0.18f), ++onTable;
            else {
                // En fila: el primero en el centro y los demás a un lado y a otro.
                params["position"] = Vec3(place, 0, people ? 1.f : 0.f);
                ++thing;
                const float gap = small(kind) ? 0.35f : 1.7f;
                place = (thing % 2 ? 1.f : -1.f) * gap * float((thing + 1) / 2);
            }
            solid.push_back(put(o->type, o->name, params, 100));
        } else if (const auto s = sound(item.text, has(words::plain(item.text), "musica"))) heard.push_back(put(s->type, s->name, s->params, 300));
        x += 190;
    }
    std::erase(made, kNoNode), std::erase(solid, kNoNode), std::erase(heard, kNoNode);
    if (made.empty()) return {};

    if (!solid.empty()) joinScene(graph, scenery, solid, x, made);
    for (const NodeId id : heard) {
        if (graph.displayNode() != kNoNode) graph.connect(graph.displayNode(), id, 0);
        graph.setDisplayNode(id);
    }
    return made;
}

NodeId add(Graph& graph, const Object& object) {
    // Se coloca y se une a la escena como algo conocido, y se le cambia el contenido.
    const auto made = add(graph, object.type == "foley" ? "sonido de lluvia" : "una caja");
    if (made.empty() || graph.find(made[0])->type != object.type) throw std::invalid_argument("Solo se pueden añadir objetos hechos con piezas y efectos de sonido");
    const NodeType& type = graph.typeOf(*graph.find(made[0]));
    for (const ParamSpec& p : type.params)
        if (const auto it = object.params.find(p.name); it != object.params.end()) graph.setParam(made[0], p.name, it->second);
        else if (p.name != "position") graph.setParam(made[0], p.name, p.defaultValue);
    if (const std::string name = words::trimmed(object.name); !name.empty()) graph.setName(made[0], name.size() > 40 ? "Objeto" : name);
    return made[0];
}

}  // namespace ff::create
