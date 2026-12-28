#include "ff/graph.h"

#include <algorithm>
#include <set>

namespace ff {
namespace {

/// Los nombres se escriben también en la línea de comandos como nodo.valor,
/// así que no llevan espacios ni puntos.
std::string cleanName(std::string_view text) {
    const auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!text.empty() && isSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && isSpace(text.back())) text.remove_suffix(1);
    std::string result(text);
    for (char& c : result)
        if (isSpace(c) || c == '.' || c == '=') c = '_';
    return result;
}

/// Nombre de partida para un nodo nuevo: «Separar piezas» da «separar_piezas1».
std::string defaultName(const NodeType& type) {
    std::string name = cleanName(type.label) + "1";
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return name;
}

}  // namespace

const Node* Graph::find(NodeId id) const {
    const auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : &it->second;
}

const Node* Graph::findByName(std::string_view name) const {
    for (const auto& [id, node] : nodes_)
        if (node.name == name) return &node;
    return nullptr;
}

const NodeType& Graph::typeOf(const Node& node) const { return *registry_->find(node.type); }

Node& Graph::at(NodeId id) {
    const auto it = nodes_.find(id);
    if (it == nodes_.end()) throw std::invalid_argument("El nodo no existe");
    return it->second;
}

std::string Graph::uniqueName(std::string_view wanted, NodeId self) const {
    std::set<std::string_view> taken;
    for (const auto& [id, node] : nodes_)
        if (id != self) taken.insert(node.name);
    if (!taken.contains(wanted)) return std::string(wanted);
    while (wanted.size() > 1 && wanted.back() >= '0' && wanted.back() <= '9') wanted.remove_suffix(1);
    for (int n = 1;; ++n)
        if (auto name = std::string(wanted) + std::to_string(n); !taken.contains(name)) return name;
}

NodeId Graph::addNode(std::string_view typeId, float x, float y) {
    const NodeType* type = registry_->find(typeId);
    if (!type) throw std::invalid_argument("No existe el tipo de nodo «" + std::string(typeId) + "»");
    Node node;
    node.id = nextId_++;
    node.type = type->id;
    node.name = uniqueName(defaultName(*type), node.id);
    node.x = x;
    node.y = y;
    for (const auto& p : type->params) node.params.emplace(p.name, p.defaultValue);
    if (!type->variadic) node.inputs.assign(type->inputs.size(), kNoNode);
    const NodeId id = node.id;
    nodes_.emplace(id, std::move(node));
    if (display_ == kNoNode) display_ = id;
    return id;
}

void Graph::restoreNode(Node node) {
    const NodeType* type = registry_->find(node.type);
    if (!type) throw std::invalid_argument("No existe el tipo de nodo «" + node.type + "»");
    if (node.id <= kNoNode || nodes_.contains(node.id))
        throw std::invalid_argument("Identificador de nodo repetido o no válido: " + std::to_string(node.id));
    ParamMap params;
    for (const auto& p : type->params) {
        const auto it = node.params.find(p.name);
        params.emplace(p.name, it == node.params.end() ? p.defaultValue : p.sanitize(it->second));
    }
    node.params = std::move(params);
    auto keys = std::move(node.keys);
    node.keys.clear();
    node.name = cleanName(node.name);
    node.name = uniqueName(node.name.empty() ? defaultName(*type) : node.name, node.id);
    // Las conexiones se añaden después con connect(), que las comprueba.
    node.inputs.assign(type->variadic ? 0 : type->inputs.size(), kNoNode);
    nextId_ = std::max(nextId_, node.id + 1);
    const NodeId id = node.id;
    nodes_.emplace(id, std::move(node));
    for (auto& [name, list] : keys)
        for (Keyframe& k : list) setKey(id, name, k.frame, std::move(k.value));
}

void Graph::removeNode(NodeId id) {
    const auto it = nodes_.find(id);
    if (it == nodes_.end()) return;
    if (display_ == id) {
        display_ = kNoNode;
        for (NodeId input : it->second.inputs)
            if (input != kNoNode) {
                display_ = input;
                break;
            }
    }
    nodes_.erase(it);
    for (auto& [otherId, node] : nodes_) {
        if (typeOf(node).variadic)
            std::erase(node.inputs, id);
        else
            std::replace(node.inputs.begin(), node.inputs.end(), id, kNoNode);
    }
}

std::vector<NodeId> Graph::duplicate(const std::vector<NodeId>& ids, float dx, float dy) {
    std::map<NodeId, NodeId> copyOf;
    std::vector<NodeId> copies;
    for (NodeId id : ids) {
        const Node* original = find(id);
        if (!original || copyOf.contains(id)) continue;
        Node copy = *original;
        copy.id = nextId_++;
        copy.name = uniqueName(original->name, copy.id);
        copy.x += dx;
        copy.y += dy;
        copyOf[id] = copy.id;
        copies.push_back(copy.id);
        nodes_.emplace(copy.id, std::move(copy));
    }
    for (NodeId id : copies)
        for (NodeId& input : at(id).inputs)
            if (const auto it = copyOf.find(input); it != copyOf.end()) input = it->second;
    return copies;
}

bool Graph::canConnect(NodeId from, NodeId to, size_t slot) const {
    const Node *source = find(from), *target = find(to);
    if (!source || !target) return false;
    const bool variadic = typeOf(*target).variadic;
    if (slot >= target->inputs.size() + (variadic ? 1 : 0)) return false;
    const auto needed = upstream(from);
    return std::find(needed.begin(), needed.end(), to) == needed.end();
}

bool Graph::connect(NodeId from, NodeId to, size_t slot) {
    if (!canConnect(from, to, slot)) return false;
    auto& inputs = at(to).inputs;
    if (slot == inputs.size())
        inputs.push_back(from);
    else
        inputs[slot] = from;
    return true;
}

void Graph::disconnect(NodeId to, size_t slot) {
    Node& node = at(to);
    if (slot >= node.inputs.size()) return;
    if (typeOf(node).variadic)
        node.inputs.erase(node.inputs.begin() + std::ptrdiff_t(slot));
    else
        node.inputs[slot] = kNoNode;
}

void Graph::setParam(NodeId id, std::string_view name, ParamValue value) {
    Node& node = at(id);
    const ParamSpec* spec = typeOf(node).findParam(name);
    if (!spec) throw std::invalid_argument("«" + node.name + "» no tiene el valor «" + std::string(name) + "»");
    node.params.find(name)->second = spec->sanitize(std::move(value));
}

bool Graph::canAnimate(ParamType type) {
    return type == ParamType::Int || type == ParamType::Float || type == ParamType::Vector;
}

void Graph::setKey(NodeId id, std::string_view name, int frame, ParamValue value) {
    Node& node = at(id);
    const ParamSpec* spec = typeOf(node).findParam(name);
    if (!spec || !canAnimate(spec->type))
        throw std::invalid_argument("«" + std::string(name) + "» no se puede animar en «" + node.name + "»");
    value = spec->sanitize(std::move(value));
    auto& keys = node.keys[std::string(name)];
    const auto it = std::find_if(keys.begin(), keys.end(), [&](const Keyframe& k) { return k.frame >= frame; });
    if (it != keys.end() && it->frame == frame) it->value = std::move(value);
    else keys.insert(it, {frame, std::move(value)});
}

void Graph::removeKey(NodeId id, std::string_view name, int frame) {
    Node& node = at(id);
    const auto it = node.keys.find(name);
    if (it == node.keys.end()) return;
    const auto key = std::find_if(it->second.begin(), it->second.end(), [&](const Keyframe& k) { return k.frame == frame; });
    if (key == it->second.end()) return;
    if (it->second.size() == 1) {
        node.params.find(name)->second = key->value;
        node.keys.erase(it);
    } else {
        it->second.erase(key);
    }
}

void Graph::setTimeline(Timeline timeline) {
    timeline.last = std::clamp(timeline.last, 1, 100000);
    timeline.fps = std::clamp(timeline.fps, 1, 240);
    timeline_ = timeline;
}

bool Graph::dependsOnTime(NodeId id) const {
    const auto needed = upstream(id);
    return std::any_of(needed.begin(), needed.end(), [&](NodeId n) {
        const Node& node = *find(n);
        const NodeType& type = typeOf(node);
        return !node.keys.empty() || type.simulate || (type.usesTime && type.usesTime(node.params));
    });
}

void Graph::setPosition(NodeId id, float x, float y) {
    Node& node = at(id);
    node.x = x;
    node.y = y;
}

void Graph::setName(NodeId id, std::string_view name) {
    Node& node = at(id);
    if (const std::string clean = cleanName(name); !clean.empty()) node.name = uniqueName(clean, id);
}

void Graph::setDisplayNode(NodeId id) {
    if (id == kNoNode || nodes_.contains(id)) display_ = id;
}

std::vector<NodeId> Graph::upstream(NodeId id) const {
    std::vector<NodeId> order;
    if (!nodes_.contains(id)) return order;
    // Recorrido en profundidad con pila propia: una cadena larga no debe agotar la del programa.
    struct Step {
        const Node* node;
        size_t nextInput;
    };
    std::set<NodeId> seen{id};
    std::vector<Step> stack{{find(id), 0}};
    while (!stack.empty()) {
        auto& [node, next] = stack.back();
        if (next == node->inputs.size()) {
            order.push_back(node->id);
            stack.pop_back();
            continue;
        }
        const NodeId input = node->inputs[next++];
        if (input != kNoNode && seen.insert(input).second) stack.push_back({find(input), 0});
    }
    return order;
}

}  // namespace ff
