#include "ff/project_io.h"

#include "ff/files.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>

namespace ff {
namespace {

using Json = nlohmann::ordered_json;

constexpr const char* kFormat = "fracture-fusion";
constexpr int kVersion = 2;

/// El número decimal más corto que representa este float: 0.1 y no 0.10000000149.
double shortest(float value) {
    char buffer[32];
    const auto end = std::to_chars(buffer, buffer + sizeof buffer, value).ptr;
    double result = 0;
    std::from_chars(buffer, end, result);
    return result;
}

bool isFile(ParamType type) { return type == ParamType::FileOpen || type == ParamType::FileSave; }

Json toJson(const ParamValue& value) {
    return std::visit(
        [](const auto& v) -> Json {
            if constexpr (std::is_same_v<std::decay_t<decltype(v)>, Vec3>)
                return Json::array({shortest(v.x()), shortest(v.y()), shortest(v.z())});
            else
                return v;
        },
        value);
}

/// Valor del tipo que espera el parámetro. Lanza std::invalid_argument si no encaja.
ParamValue fromJson(const Json& json, const ParamSpec& spec) {
    const auto mismatch = [] { throw std::invalid_argument("no es del tipo esperado"); };
    switch (spec.type) {
        case ParamType::Bool:
            if (!json.is_boolean()) mismatch();
            return json.get<bool>();
        case ParamType::Int:
            if (!json.is_number()) mismatch();
            return int(std::clamp(json.get<double>(), spec.hardMin, spec.hardMax));
        case ParamType::Float:
            if (!json.is_number()) mismatch();
            return json.get<double>();
        case ParamType::Vector: {
            if (!json.is_array() || json.size() != 3) mismatch();
            Vec3 v;
            for (int i = 0; i < 3; ++i) {
                if (!json[size_t(i)].is_number()) mismatch();
                v[i] = json[size_t(i)].get<float>();
            }
            return v;
        }
        default:
            if (!json.is_string()) mismatch();
            return json.get<std::string>();
    }
}

}  // namespace

void saveProject(const Graph& graph, const std::filesystem::path& path) {
    std::error_code ignored;
    const auto folder = std::filesystem::absolute(path, ignored).parent_path().lexically_normal();
    Json nodes = Json::array();
    for (const auto& [id, node] : graph.nodes()) {
        Json params = Json::object();
        for (const ParamSpec& spec : graph.typeOf(node).params) {
            ParamValue value = node.params.at(spec.name);
            if (isFile(spec.type)) {
                const auto file = fromUtf8(std::get<std::string>(value));
                const auto relative = file.lexically_normal().lexically_relative(folder);
                if (file.is_absolute() && !relative.empty() && *relative.begin() != "..") value = toUtf8(relative);
            }
            params[spec.name] = toJson(value);
        }
        Json keys = Json::object();
        for (const auto& [name, list] : node.keys)
            for (const Keyframe& k : list) keys[name].push_back({k.frame, toJson(k.value)});
        nodes.push_back({{"id", id},
                         {"type", node.type},
                         {"name", node.name},
                         {"position", {shortest(node.x), shortest(node.y)}},
                         {"inputs", node.inputs},
                         {"params", std::move(params)}});
        if (!keys.empty()) nodes.back()["keys"] = std::move(keys);
    }
    const Json project{{"format", kFormat}, {"version", kVersion}, {"display", graph.displayNode()},
                       {"timeline", {{"last", graph.timeline().last}, {"fps", graph.timeline().fps}}}, {"nodes", nodes}};
    try {
        writeFileSafely(path, project.dump(2, ' ', false, Json::error_handler_t::replace) + "\n");
    } catch (const std::exception& e) {
        throw ProjectError(e.what());
    }
}

LoadedProject loadProject(const std::filesystem::path& path, const Registry& registry) {
    std::string text;
    try {
        text = readFile(path);
    } catch (const std::exception& e) {
        throw ProjectError(e.what());
    }
    const std::string name = "«" + toUtf8(path.filename()) + "»";
    const Json project = Json::parse(text, nullptr, false);
    if (!project.is_object() || project.value("format", Json()) != kFormat)
        throw ProjectError(name + " no es un proyecto de FRACTURE-FUSION");
    if (!project.contains("version") || !project["version"].is_number_integer())
        throw ProjectError(name + " está dañado: no indica su versión");
    if (project["version"].get<int64_t>() > kVersion)
        throw ProjectError(name + " se guardó con una versión más nueva del programa");

    std::error_code ignored;
    const auto folder = std::filesystem::absolute(path, ignored).parent_path().lexically_normal();
    LoadedProject result{Graph(registry), {}};
    try {
        if (project.contains("timeline")) {
            const Json& t = project["timeline"];
            result.graph.setTimeline({t.value("last", 120), t.value("fps", 24)});
        }
        const Json& nodes = project.at("nodes");
        if (!nodes.is_array()) throw std::invalid_argument("la lista de nodos no es válida");
        for (const Json& item : nodes) {
            Node node;
            node.id = item.at("id").get<int>();
            node.type = item.at("type").get<std::string>();
            node.name = item.value("name", std::string());
            if (item.contains("position")) {
                node.x = item["position"].at(0).get<float>();
                node.y = item["position"].at(1).get<float>();
            }
            const NodeType* type = registry.find(node.type);
            if (!type) throw std::invalid_argument("no existe el tipo de nodo «" + node.type + "». Puede que falte una extensión");
            if (item.contains("params"))
                for (const auto& [key, json] : item["params"].items()) {
                    const std::string where = "Nodo «" + node.name + "»: ";
                    const ParamSpec* spec = type->findParam(key);
                    if (!spec) {
                        result.warnings.push_back(where + "se ignora «" + key + "», que esta versión no conoce");
                        continue;
                    }
                    try {
                        ParamValue value = spec->sanitize(fromJson(json, *spec));
                        if (isFile(spec->type)) {
                            const auto file = fromUtf8(std::get<std::string>(value));
                            if (!file.empty() && file.is_relative()) value = toUtf8((folder / file).lexically_normal());
                        }
                        node.params.emplace(key, std::move(value));
                    } catch (const std::invalid_argument&) {
                        result.warnings.push_back(where + "«" + spec->label +
                                                  "» no es válido y se usa el valor por defecto");
                    }
                }
            if (item.contains("keys"))
                for (const auto& [key, list] : item["keys"].items()) {
                    const ParamSpec* spec = type->findParam(key);
                    try {
                        if (!spec || !Graph::canAnimate(spec->type)) throw std::invalid_argument("");
                        std::vector<Keyframe> keys;
                        for (const Json& k : list)
                            keys.push_back({k.at(0).get<int>(), spec->sanitize(fromJson(k.at(1), *spec))});
                        if (!keys.empty()) node.keys.emplace(key, std::move(keys));
                    } catch (const std::invalid_argument&) {
                        result.warnings.push_back("Nodo «" + node.name + "»: se ignora la animación de «" + key + "»");
                    }
                }
            result.graph.restoreNode(std::move(node));
        }
        for (const Json& item : nodes) {
            if (!item.contains("inputs")) continue;
            const NodeId id = item["id"].get<int>();
            size_t slot = 0;
            for (const Json& input : item["inputs"]) {
                const NodeId from = input.get<int>();
                if (from != kNoNode && !result.graph.connect(from, id, slot))
                    throw std::invalid_argument("la conexión de " + std::to_string(from) + " a " + std::to_string(id) +
                                                " no es posible");
                ++slot;
            }
        }
        result.graph.setDisplayNode(project.value("display", result.graph.displayNode()));
    } catch (const nlohmann::json::exception&) {
        throw ProjectError(name + " está dañado: falta información de algún nodo");
    } catch (const std::invalid_argument& e) {
        throw ProjectError(name + " está dañado: " + e.what());
    }
    return result;
}

}  // namespace ff
