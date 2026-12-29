#include "ff/node_type.h"

#include "ff/files.h"

#include <algorithm>
#include <cmath>

namespace ff {

ParamSpec ParamSpec::boolean(std::string name, std::string label, bool value) {
    ParamSpec s;
    s.name = std::move(name);
    s.label = std::move(label);
    s.type = ParamType::Bool;
    s.defaultValue = value;
    return s;
}

ParamSpec ParamSpec::integer(std::string name, std::string label, int value, int softMin, int softMax) {
    ParamSpec s;
    s.name = std::move(name);
    s.label = std::move(label);
    s.type = ParamType::Int;
    s.defaultValue = value;
    s.softMin = softMin;
    s.softMax = softMax;
    s.hardMin = std::numeric_limits<int>::min();
    s.hardMax = std::numeric_limits<int>::max();
    return s;
}

ParamSpec ParamSpec::real(std::string name, std::string label, double value, double softMin, double softMax) {
    ParamSpec s;
    s.name = std::move(name);
    s.label = std::move(label);
    s.type = ParamType::Float;
    s.defaultValue = value;
    s.softMin = softMin;
    s.softMax = softMax;
    // Las coordenadas se guardan en simple precisión; más allá dejarían de ser fiables.
    s.hardMin = -1e6;
    s.hardMax = 1e6;
    return s;
}

ParamSpec ParamSpec::vector(std::string name, std::string label, Vec3 value, double softMin, double softMax) {
    ParamSpec s = real(std::move(name), std::move(label), 0, softMin, softMax);
    s.type = ParamType::Vector;
    s.defaultValue = value;
    return s;
}

ParamSpec ParamSpec::choice(std::string name, std::string label,
                            std::vector<std::pair<std::string, std::string>> choices) {
    ParamSpec s;
    s.name = std::move(name);
    s.label = std::move(label);
    s.type = ParamType::Choice;
    s.defaultValue = choices.front().first;
    s.choices = std::move(choices);
    return s;
}

ParamSpec ParamSpec::text(std::string name, std::string label, std::string value) {
    ParamSpec s;
    s.name = std::move(name);
    s.label = std::move(label);
    s.type = ParamType::Text;
    s.defaultValue = std::move(value);
    return s;
}

ParamSpec ParamSpec::drawn(std::string name, std::string label) {
    ParamSpec s = text(std::move(name), std::move(label), {});
    s.inView = true;
    return s;
}

ParamSpec ParamSpec::imageFile(std::string name, std::string label) {
    ParamSpec s = file(std::move(name), std::move(label), ParamType::FileOpen);
    s.image = true;
    return s;
}

ParamSpec ParamSpec::soundFile(std::string name, std::string label) {
    ParamSpec s = file(std::move(name), std::move(label), ParamType::FileOpen);
    s.sound = true;
    return s;
}

ParamSpec ParamSpec::file(std::string name, std::string label, ParamType openOrSave) {
    ParamSpec s;
    s.name = std::move(name);
    s.label = std::move(label);
    s.type = openOrSave;
    s.defaultValue = std::string();
    return s;
}

ParamSpec&& ParamSpec::limits(double min, double max) && {
    hardMin = min;
    hardMax = max;
    return std::move(*this);
}

ParamSpec&& ParamSpec::tip(std::string text) && {
    help = std::move(text);
    return std::move(*this);
}

ParamValue ParamSpec::sanitize(ParamValue value) const {
    const auto reject = [&](const char* why) {
        throw std::invalid_argument("Valor no válido para «" + label + "»: " + why);
    };
    // Un número entero también vale donde se espera uno real.
    if ((type == ParamType::Float) && std::holds_alternative<int>(value))
        value = double(std::get<int>(value));
    if (value.index() != defaultValue.index()) reject("no es del tipo esperado");

    if (auto* i = std::get_if<int>(&value)) {
        *i = int(std::clamp(double(*i), hardMin, hardMax));
    } else if (auto* d = std::get_if<double>(&value)) {
        if (!std::isfinite(*d)) reject("no es un número");
        *d = std::clamp(*d, hardMin, hardMax);
    } else if (auto* v = std::get_if<Vec3>(&value)) {
        if (!v->allFinite()) reject("no es un número");
        *v = v->cwiseMax(float(hardMin)).cwiseMin(float(hardMax));
    } else if (type == ParamType::Choice) {
        const auto& id = std::get<std::string>(value);
        if (std::none_of(choices.begin(), choices.end(), [&](const auto& c) { return c.first == id; }))
            reject("no es una de las opciones");
    }
    return value;
}

const Geometry& CookContext::input(size_t index) const {
    if (!hasInput(index)) throw CookError("Falta conectar una entrada");
    return *inputs_[index];
}

std::filesystem::path CookContext::getPath(std::string_view name) const {
    const std::string& text = getString(name);
    if (text.empty()) return {};
    const std::filesystem::path path = fromUtf8(text);
    return path.is_absolute() ? path : baseDir_ / path;
}

void CookContext::warn(std::string text) {
    if (!warnings_.empty()) warnings_ += '\n';
    warnings_ += text;
}

const ParamSpec* NodeType::findParam(std::string_view name) const {
    const auto it = std::find_if(params.begin(), params.end(), [&](const auto& p) { return p.name == name; });
    return it == params.end() ? nullptr : &*it;
}

void Registry::add(NodeType type) {
    if (find(type.id)) throw std::logic_error("Tipo de nodo repetido: " + type.id);
    types_.push_back(std::make_unique<const NodeType>(std::move(type)));
}

const NodeType* Registry::find(std::string_view id) const {
    const auto it = std::find_if(types_.begin(), types_.end(), [&](const auto& t) { return t->id == id; });
    return it == types_.end() ? nullptr : it->get();
}

}  // namespace ff
