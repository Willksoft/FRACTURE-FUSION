#include "ff/files.h"
#include "ff/script.h"
#include "hash.h"
#include "nodes/nodes.h"
#include "script/process.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <mutex>

namespace ff {
namespace script {

extern const std::string_view kWorkerSource;

namespace {

using Json = nlohmann::json;

constexpr uint32_t kMaxHeader = 64u << 20;

/// Sin la carpeta actual entre los sitios de los que Python importa: un proyecto
/// ajeno podría tener al lado un módulo con el nombre de uno conocido.
constexpr const char* kStart =
    "import sys;sys.path[:]=[p for p in sys.path if p];"
    "exec(compile(sys.stdin.buffer.read(int(sys.stdin.buffer.readline())),'ffusion','exec'))";

bool sendJson(Process& p, const Json& json) {
    const std::string text = json.dump(-1, ' ', false, Json::error_handler_t::replace);
    const auto size = uint32_t(text.size());
    return p.write(&size, 4) && p.write(text.data(), text.size());
}

bool receiveJson(Process& p, Json& json) {
    uint32_t size = 0;
    if (!p.read(&size, 4) || size > kMaxHeader) return false;
    std::string text(size, '\0');
    if (!p.read(text.data(), size)) return false;
    json = Json::parse(text, nullptr, false);
    return json.is_object();
}

/// Intérpretes en espera. Arrancar uno tarda; usarlo, muy poco.
struct Pool {
    std::mutex mutex;
    std::vector<std::unique_ptr<Process>> idle;
    std::filesystem::path program;
    std::string version;
};

Pool& pool() {
    static Pool p;
    return p;
}

std::unique_ptr<Process> launch(const std::filesystem::path& program, std::string& version) {
    auto p = Process::start(program, {"-c", kStart});
    // Python lee sin búfer previo al traductor de líneas: primero la longitud y luego el código.
    const std::string size = std::to_string(kWorkerSource.size()) + "\n";
    Json hello;
    if (!p || !p->write(size.data(), size.size()) || !p->write(kWorkerSource.data(), kWorkerSource.size()) || !receiveJson(*p, hello))
        return nullptr;
    version = hello.value("ready", std::string());
    return p;
}

std::unique_ptr<Process> acquire() {
    Pool& shared = pool();
    const std::lock_guard lock(shared.mutex);
    if (!shared.idle.empty()) {
        auto p = std::move(shared.idle.back());
        shared.idle.pop_back();
        return p;
    }
    if (!shared.program.empty()) return launch(shared.program, shared.version);
    std::vector<std::filesystem::path> candidates;
#ifdef _WIN32
    if (const wchar_t* chosen = _wgetenv(L"FF_PYTHON")) candidates.emplace_back(chosen);
    constexpr const char* names[] = {"python", "python3", "py"};
#else
    if (const char* chosen = std::getenv("FF_PYTHON")) candidates.emplace_back(chosen);
    constexpr const char* names[] = {"python3", "python"};
#endif
    if (candidates.empty())
        for (const char* name : names)
            for (auto& path : findPrograms(name)) candidates.push_back(std::move(path));
    for (const auto& path : candidates)
        if (auto p = launch(path, shared.version)) {
            shared.program = path;
            return p;
        }
    return nullptr;
}

void release(std::unique_ptr<Process> p) {
    Pool& shared = pool();
    const std::lock_guard lock(shared.mutex);
    if (shared.idle.size() < 4) shared.idle.push_back(std::move(p));
}

/// Columnas de una geometría, en el orden en que se envían sus datos.
struct Outgoing {
    Json header;
    std::vector<std::pair<const void*, size_t>> blobs;

    void add(const char* table, std::string_view name, const char* kind, const void* data, size_t count) {
        header["columns"].push_back({table, name, kind, count});
        blobs.emplace_back(data, count * 4);
    }
    explicit Outgoing(const Geometry& g) {
        header = {{"volumes", !g.volumes.empty()}, {"columns", Json::array()}};
        add("topology", "starts", "i", g.primStarts().data(), g.primStarts().size());
        add("topology", "vertices", "i", g.vertices().data(), g.vertices().size());
        const auto addTable = [&](const char* label, const AttributeTable& t) {
            for (const auto& name : t.names())
                std::visit([&](const auto& c) {
                    using T = typename std::decay_t<decltype(c)>::value_type;
                    if constexpr (std::is_same_v<T, Vec3>) add(label, name, "v", c.data(), c.size() * 3);
                    else add(label, name, std::is_same_v<T, float> ? "f" : "i", c.data(), c.size());
                }, *t.data(name));
        };
        addTable("point", g.points);
        addTable("prim", g.prims);
        addTable("detail", g.detail);
    }
};

struct Lost {};  ///< El intérprete ha dejado de responder.

Geometry receive(Process& p, const Json& header) {
    struct Column {
        std::string table, name, kind;
        AttributeData data;
    };
    std::vector<Column> columns;
    std::vector<int32_t> starts{0}, vertices;
    std::vector<Vec3> positions;
    // Antes de comprobar nada se lee todo, para que la conversación siga en orden.
    for (const Json& c : header.at("columns")) {
        Column column{c.at(0), c.at(1), c.at(2), {}};
        const auto count = c.at(3).get<size_t>();
        if (column.kind == "v" && count % 3 != 0) throw Lost{};
        const auto fill = [&](auto& values, size_t n) {
            values.resize(n);
            if (!p.read(values.data(), count * 4)) throw Lost{};
        };
        if (column.kind == "v") fill(column.data.emplace<std::vector<Vec3>>(), count / 3);
        else if (column.kind == "f") fill(column.data.emplace<std::vector<float>>(), count);
        else fill(column.data.emplace<std::vector<int32_t>>(), count);
        if (column.table == "topology") (column.name == "starts" ? starts : vertices) = std::get<std::vector<int32_t>>(std::move(column.data));
        else if (column.table == "point" && column.name == attr::position) positions = std::get<std::vector<Vec3>>(std::move(column.data));
        else columns.push_back(std::move(column));
    }
    for (const Vec3& q : positions)
        if (!q.allFinite() || q.cwiseAbs().maxCoeff() > 1e6f) throw CookError("Hay puntos con una posición que no es un número válido");
    Geometry g;
    try {
        g = Geometry::fromPolygons(std::move(positions), std::move(starts), std::move(vertices));
    } catch (const std::invalid_argument& e) {
        throw CookError(e.what());
    }
    for (size_t i = 0; i < g.primCount(); ++i)
        if (g.prim(i).size() < 3) throw CookError("Una cara necesita al menos tres puntos");
    for (Column& c : columns) {
        AttributeTable& table = c.table == "point" ? g.points : c.table == "prim" ? g.prims : g.detail;
        std::visit([&](auto& values) {
            using T = typename std::decay_t<decltype(values)>::value_type;
            if (values.size() != table.size()) throw CookError("El atributo «" + c.name + "» no tiene un valor por elemento");
            table.edit<T>(c.name) = std::move(values);
        }, c.data);
    }
    return g;
}

/// Envía una petición y devuelve la respuesta. Al cancelar se termina el
/// intérprete: es la única forma de parar un código que no acaba.
Json ask(const Json& request, const std::vector<Outgoing>& inputs, std::stop_token stop, Geometry* result, std::string* log) {
    auto p = acquire();
    if (!p)
        throw CookError("No se ha encontrado Python 3.8 o posterior. Instálalo desde python.org, o indica dónde está "
                        "en la variable FF_PYTHON");
    Json answer;
    bool alive = false;
    std::string error;
    {
        const std::stop_callback onStop(stop, [&] { p->kill(); });
        alive = sendJson(*p, request);
        for (const auto& in : inputs)
            for (const auto& [data, size] : in.blobs) alive = alive && p->write(data, size);
        alive = alive && receiveJson(*p, answer);
        if (alive && result && answer.contains("geometry")) try {
            *result = receive(*p, answer["geometry"]);
        } catch (const CookError& e) {
            error = e.what();
        } catch (const Lost&) {
            alive = false;
        }
    }
    if (stop.stop_requested()) throw Cancelled{};
    if (!alive) throw CookError("Python se ha cerrado mientras ejecutaba el código");
    release(std::move(p));
    if (log) *log = answer.value("log", std::string());
    if (answer.contains("error")) error = answer["error"].get<std::string>();
    if (!error.empty()) throw CookError(error);
    return answer;
}

Json toJson(const ParamValue& value) {
    return std::visit([](const auto& v) -> Json {
        if constexpr (std::is_same_v<std::decay_t<decltype(v)>, Vec3>) return Json::array({v.x(), v.y(), v.z()});
        else return v;
    }, value);
}

/// `op`: "inline" para el nodo Python y "extension" para un archivo con cook().
Geometry cook(CookContext& c, const char* op, const std::string& name, const std::string& code, const std::vector<ParamSpec>& specs) {
    Json params = Json::object(), headers = Json::array();
    for (const ParamSpec& s : specs)
        if (s.name != "code") params[s.name] = toJson(c.getValue(s.name));
    std::vector<Outgoing> inputs;
    for (size_t i = 0; i < c.inputCount(); ++i) {
        if (c.hasInput(i)) inputs.emplace_back(c.input(i));
        headers.push_back(c.hasInput(i) ? inputs.back().header : Json());
    }
    Geometry result;
    std::string log;
    const Json answer = ask({{"op", op}, {"name", name}, {"code", code}, {"params", params}, {"inputs", headers},
                             {"frame", c.frame()}, {"fps", std::lround(1 / c.frameSeconds())}, {"time", c.seconds()}},
                            inputs, c.stopToken(), &result, &log);
    for (const Json& i : answer.at("geometry").at("volumes"))
        if (i.is_number_unsigned() && c.hasInput(i.get<size_t>())) {
            const auto& smoke = c.input(i.get<size_t>()).volumes;
            result.volumes.insert(result.volumes.end(), smoke.begin(), smoke.end());
        }
    while (!log.empty() && log.back() == '\n') log.pop_back();
    if (!log.empty()) c.warn(log);
    return result;
}

ParamSpec specOf(const Json& p) {
    const auto name = p.at("name").get<std::string>(), label = p.value("label", name), type = p.value("type", std::string("float"));
    if (name.empty() || name == "code" || name == "inputs" || name == "frame" || name == "fps" || name == "time")
        throw std::invalid_argument("un parámetro no se puede llamar «" + name + "»");
    const double low = p.value("min", 0.0), high = std::max(p.value("max", 1.0), low + 1e-6);
    ParamSpec s;
    if (type == "float") s = ParamSpec::real(name, label, p.value("default", 0.0), low, high);
    else if (type == "int") s = ParamSpec::integer(name, label, p.value("default", 0), int(low), std::max(int(high), int(low) + 1));
    else if (type == "bool") s = ParamSpec::boolean(name, label, p.value("default", false));
    else if (type == "vector") {
        const auto v = p.value("default", std::array<float, 3>{0, 0, 0});
        s = ParamSpec::vector(name, label, Vec3(v[0], v[1], v[2]), low, high);
    } else if (type == "text") s = ParamSpec::text(name, label, p.value("default", std::string()));
    else if (type == "choice") {
        std::vector<std::pair<std::string, std::string>> options;
        for (const auto& o : p.at("choices")) {
            if (o.is_array()) options.emplace_back(o.at(0), o.at(1));
            else options.emplace_back(o, o);
        }
        if (options.empty()) throw std::invalid_argument("«" + name + "» no tiene opciones");
        s = ParamSpec::choice(name, label, options);
        s.defaultValue = p.value("default", options.front().first);
    } else throw std::invalid_argument("no existe el tipo de parámetro «" + type + "»");
    s.help = p.value("help", std::string());
    s.defaultValue = s.sanitize(s.defaultValue);
    return s;
}

NodeType typeOf(const Json& d, const std::filesystem::path& file) {
    NodeType type;
    type.id = d.at("id").get<std::string>();
    type.label = d.value("label", type.id);
    type.category = d.value("category", std::string("Extensiones"));
    type.description = d.value("description", std::string());
    for (const Json& i : d.value("inputs", Json::array({"Geometría"}))) {
        if (i.is_string()) type.inputs.push_back({i.get<std::string>()});
        else type.inputs.push_back({i.at("label").get<std::string>(), i.value("optional", false)});
    }
    for (const Json& p : d.value("params", Json::array())) {
        ParamSpec s = specOf(p);
        if (type.findParam(s.name)) throw std::invalid_argument("se repite el parámetro «" + s.name + "»");
        type.params.push_back(std::move(s));
    }
    if (d.value("animated", false)) type.usesTime = [](const ParamMap&) { return true; };
    // El código se lee en cada cálculo: al guardar el archivo basta con recalcular.
    type.externalKey = [file](const CookContext&) {
        Hasher h;
        try {
            h.add(readFile(file));
        } catch (const std::exception&) {}
        return h.value();
    };
    type.cook = [file, params = type.params](CookContext& c) {
        return cook(c, "extension", toUtf8(file.filename()), readFile(file), params);
    };
    return type;
}

}  // namespace
}  // namespace script

std::string pythonVersion() {
    auto p = script::acquire();
    if (!p) return {};
    script::release(std::move(p));
    const std::lock_guard lock(script::pool().mutex);
    return script::pool().version;
}

bool hasScripts(const Graph& graph) {
    return std::any_of(graph.nodes().begin(), graph.nodes().end(), [](const auto& n) { return n.second.type == "python"; });
}

std::vector<std::string> loadExtensions(const std::filesystem::path& folder) {
    std::vector<std::string> problems;
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
        if (it->path().extension() == ".py") files.push_back(std::filesystem::absolute(it->path()));
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        const std::string name = toUtf8(file.filename());
        try {
            const auto answer = script::ask({{"op", "describe"}, {"name", name}, {"code", readFile(file)}, {"inputs", nlohmann::json::array()}},
                                            {}, {}, nullptr, nullptr);
            NodeType type = script::typeOf(answer.at("node"), file);
            if (Registry::builtin().find(type.id)) throw std::invalid_argument("ya existe un nodo «" + type.id + "»");
            Registry::extend(std::move(type));
        } catch (const nlohmann::json::exception&) {
            problems.push_back(name + ": la descripción NODE no es correcta");
        } catch (const std::exception& e) {
            problems.push_back(name + ": " + e.what());
        }
    }
    return problems;
}

void nodes::registerPython(Registry& registry) {
    NodeType type{.id = "python", .label = "Python", .category = category::extend,
                  .description = "Ejecuta código Python sobre la geometría. Lo que imprima print se ve como aviso.",
                  .inputs = {{"Geometría", true}, {"Otra", true}},
                  .params = {ParamSpec::text("code", "Código",
                                             "# geo es la geometría de la primera entrada.\n"
                                             "from math import sin\n\n"
                                             "for i, (x, y, z) in enumerate(geo.points):\n"
                                             "    geo.points[i] = (x, y + a * sin(6 * x), z)\n")
                                 .tip("Variables: geo, inputs, a, b, c, frame, time y fps."),
                             ParamSpec::real("a", "Valor a", 0.2, 0, 1), ParamSpec::real("b", "Valor b", 0, 0, 1),
                             ParamSpec::real("c", "Valor c", 0, 0, 1)}};
    type.usesTime = [](const ParamMap& params) {
        const auto& code = std::get<std::string>(params.at("code"));
        const auto mentions = [&](const char* word) { return code.find(word) != std::string::npos; };
        return mentions("frame") || mentions("time") || mentions("fps");
    };
    type.cook = [params = type.params](CookContext& c) {
        if (!c.scriptsAllowed())
            throw CookError("Este proyecto trae código Python y no tiene permiso para ejecutarlo. Permítelo solo si "
                            "confías en quien lo ha hecho");
        return script::cook(c, "inline", "código", c.getString("code"), params);
    };
    registry.add(std::move(type));
}

}  // namespace ff
