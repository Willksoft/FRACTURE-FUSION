#include "mcp.h"

#include "ff/assistant.h"
#include "ff/cooker.h"
#include "ff/files.h"
#include "ff/foley.h"
#include "ff/image.h"
#include "ff/project_io.h"
#include "ff/render/path_tracer.h"
#include "ff/screenplay.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <string>

using namespace ff;

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

Json property(const char* type, const char* what) { return {{"type", type}, {"description", what}}; }

Json tool(const char* name, const std::string& what, Json properties, std::vector<std::string> required, bool reads) {
    return {{"name", name}, {"description", what}, {"inputSchema", {{"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}}}, {"annotations", {{"readOnlyHint", reads}, {"openWorldHint", false}}}};
}

const Json kProject = property("string", "Archivo del proyecto, por ejemplo pelicula.ffp");

Json tools() {
    Json list = Json::array();
    list.push_back(tool("hacer_pelicula", "Convierte un guion en una película 3D: decorados, personas, voces, sonidos, cámaras y cortes. Devuelve la lista de planos. Reglas del guion:\n" + std::string(assistant::scriptRules()),
                        {{"proyecto", kProject}, {"guion", property("string", "El guion entero")}}, {"proyecto", "guion"}, false));
    list.push_back(tool("ver_escena", "Describe un proyecto: sus nodos, los valores que se han cambiado y cómo se unen.", {{"proyecto", kProject}}, {"proyecto"}, true));
    list.push_back(tool("crear", "Añade personas, muebles, objetos o sonidos conocidos con una frase en español: «una mujer mayor con abrigo rojo y una taza azul». Si el proyecto no existe, lo empieza.",
                        {{"proyecto", kProject}, {"frase", property("string", "Lo que se quiere añadir")}}, {"proyecto", "frase"}, false));
    list.push_back(tool("modelar", "Añade un objeto nuevo hecho con piezas. Míralo después con ver_imagen y corrígelo. Reglas de las piezas:\n" + std::string(assistant::pieceRules()),
                        {{"proyecto", kProject}, {"nombre", property("string", "Nombre del objeto")}, {"piezas", property("string", "Una pieza por renglón")},
                         {"sitio", {{"type", "array"}, {"items", {{"type", "number"}}}, {"description", "Posición [x,y,z] en metros; opcional"}}}}, {"proyecto", "nombre", "piezas"}, false));
    list.push_back(tool("cambiar", "Cambia valores de los nodos. Cada cambio es {\"accion\":\"poner\",\"nodo\":...,\"dato\":...,\"valor\":...}, {\"accion\":\"clave\",\"nodo\":...,\"dato\":...,\"fotograma\":N,\"valor\":...} o {\"accion\":\"quitar\",\"nodo\":...}. Si uno falla, no se aplica ninguno.",
                        {{"proyecto", kProject}, {"cambios", {{"type", "array"}, {"items", {{"type", "object"}}}}}}, {"proyecto", "cambios"}, false));
    list.push_back(tool("ver_imagen", "Render de un fotograma, para comprobar cómo queda.",
                        {{"proyecto", kProject}, {"fotograma", property("integer", "1 si no se indica")}, {"ancho", property("integer", "De 64 a 1280; 640 si no se indica")}, {"alto", property("integer", "De 64 a 1280; 360 si no se indica")},
                         {"muestras", property("integer", "Calidad, de 1 a 64; 8 si no se indica")}}, {"proyecto"}, true));
    list.push_back(tool("hacer_sonido", "Hace un efecto de sonido o música original y lo guarda en WAV de 48 kHz y 24 bits: «trueno lejano», «puerta de metal», «música triste».",
                        {{"archivo", property("string", "Archivo wav que se guarda")}, {"descripcion", property("string", "Qué suena, de qué material, cómo de fuerte y de lejos")}, {"variacion", property("integer", "Otra versión del mismo sonido")}}, {"archivo", "descripcion"}, false));
    return list;
}

class Server {
public:
    explicit Server(const fs::path& folder) : folder_(fs::canonical(folder)) {}

    Json answer(const Json& message) {
        const std::string method = message.value("method", "");
        const Json params = message.value("params", Json::object());
        if (method == "initialize") {
            // Se acepta la versión que pida el cliente: aquí no cambia nada entre ellas.
            const std::string version = params.is_object() ? params.value("protocolVersion", "2025-06-18") : "2025-06-18";
            return {{"protocolVersion", version}, {"capabilities", {{"tools", Json::object()}}}, {"serverInfo", {{"name", "FractureFusion"}, {"version", "1"}}},
                    {"instructions", "Estudio de cine en 3D. Empieza con hacer_pelicula o crear, mira el resultado con ver_imagen y corrige con cambiar."}};
        }
        if (method == "ping") return Json::object();
        if (method == "tools/list") return {{"tools", tools()}};
        if (method == "tools/call") {
            try {
                return {{"content", call(params.at("name").get<std::string>(), params.value("arguments", Json::object()))}, {"isError", false}};
            } catch (const std::exception& e) {
                return {{"content", Json::array({text(e.what())})}, {"isError", true}};
            }
        }
        throw std::out_of_range("No existe el método «" + method + "»");
    }

private:
    static Json text(const std::string& what) { return {{"type", "text"}, {"text", what}}; }

    static Json image(const Image& what) { return {{"type", "image"}, {"data", base64(encodePng(what))}, {"mimeType", "image/png"}}; }

    /// El archivo, siempre dentro de la carpeta y con la terminación que toca.
    fs::path file(const Json& a, const char* key, const char* ending) const {
        const fs::path asked = fromUtf8(a.at(key).get<std::string>());
        if (asked.empty() || asked.is_absolute() || asked.has_root_name()) throw std::runtime_error("El archivo tiene que ser relativo a la carpeta de trabajo");
        const fs::path full = fs::weakly_canonical(folder_ / asked), inside = full.lexically_relative(folder_);
        if (inside.empty() || *inside.begin() == "..") throw std::runtime_error("El archivo está fuera de la carpeta de trabajo");
        if (full.extension() != ending) throw std::runtime_error(std::string("El archivo tiene que terminar en ") + ending);
        return full;
    }
    static int whole(const Json& a, const char* key, int normal, int lowest, int highest) {
        const auto it = a.find(key);
        if (it == a.end() || it->is_null()) return normal;
        const double v = it->get<double>();
        if (!(v >= lowest && v <= highest)) throw std::runtime_error(std::string("«") + key + "» tiene que estar entre " + std::to_string(lowest) + " y " + std::to_string(highest));
        return int(v);
    }
    static Graph opened(const fs::path& path, bool canStart = false) {
        std::error_code error;
        if (canStart && !fs::exists(path, error)) return Graph();
        return loadProject(path).graph;
    }
    static void save(const Graph& g, const fs::path& path) {
        fs::create_directories(path.parent_path());
        saveProject(g, path);
    }

    Json call(const std::string& name, const Json& a) {
        Json out = Json::array();
        if (name == "hacer_pelicula") {
            const fs::path path = file(a, "proyecto", ".ffp");
            const auto made = screenplay::direct(screenplay::read(a.at("guion").get<std::string>()));
            save(made.graph, path);
            std::string list;
            for (const auto& s : made.shots) {
                char line[80];
                std::snprintf(line, sizeof line, "%6.2f s, dura %5.2f s: ", s.from, s.seconds);
                list += line + s.name + "\n";
            }
            for (const auto& note : made.notes) list += "Aviso: " + note + "\n";
            out.push_back(text(list));
        } else if (name == "ver_escena") {
            out.push_back(text(assistant::describe(opened(file(a, "proyecto", ".ffp")))));
        } else if (name == "crear") {
            const fs::path path = file(a, "proyecto", ".ffp");
            Graph g = opened(path, true);
            const auto made = create::add(g, a.at("frase").get<std::string>());
            if (made.empty()) throw std::runtime_error("No se sabe crear eso. Se puede modelar con piezas");
            std::string names = "Creado:";
            for (const NodeId id : made) names += " " + g.find(id)->name;
            save(g, path);
            out.push_back(text(names));
        } else if (name == "modelar" || name == "cambiar") {
            const fs::path path = file(a, "proyecto", ".ffp");
            Graph g = opened(path, name == "modelar");
            const Json changes = name == "cambiar" ? a.at("cambios") : Json::array({Json{{"accion", "objeto"}, {"nombre", a.at("nombre")}, {"piezas", a.at("piezas")}, {"sitio", a.value("sitio", Json())}}});
            std::string list;
            for (const auto& line : assistant::apply(g, changes.dump())) list += line + "\n";
            save(g, path);
            out.push_back(text(list.empty() ? "Sin cambios" : list));
        } else if (name == "ver_imagen") {
            const fs::path path = file(a, "proyecto", ".ffp");
            const Graph g = opened(path);
            const int last = std::max(1, g.timeline().last), frame = whole(a, "fotograma", 1, 1, last);
            const int width = whole(a, "ancho", 640, 64, 1280), height = whole(a, "alto", 360, 64, 1280), samples = whole(a, "muestras", 8, 1, 64);
            const CookResult made = cooker_.cook(g, g.displayNode(), path.parent_path(), {}, frame);
            for (const auto& [id, report] : made.reports)
                if (!report.message.empty() && g.find(id)) out.push_back(text(g.find(id)->name + ": " + report.message));
            if (!made.geometry) throw std::runtime_error(out.empty() ? "No hay nada que ver" : out[0]["text"].get<std::string>());
            if (made.geometry->picture) {
                out.push_back(image(made.geometry->picture->image()));
                return out;
            }
            OrbitCamera camera;
            camera.frame(made.geometry->bounds(), float(width) / float(height));
            PathTracer tracer(made.geometry, camera, width, height, false, RenderDevice::Auto);
            for (int i = 0; i < samples; ++i) tracer.addSample();
            out.push_back(image(tracer.image()));
        } else if (name == "hacer_sonido") {
            const fs::path path = file(a, "archivo", ".wav");
            auto effect = foley::describe(a.at("descripcion").get<std::string>());
            if (!effect) throw std::runtime_error("No se sabe hacer ese sonido");
            effect->seed = whole(a, "variacion", 1, 0, 1'000'000);
            const Sound s = foley::make(*effect);
            fs::create_directories(path.parent_path());
            foley::saveWav24(s, path);
            char line[60];
            std::snprintf(line, sizeof line, "Guardado: %.1f segundos", s.seconds());
            out.push_back(text(line));
        } else
            throw std::runtime_error("No existe la herramienta «" + name + "»");
        return out;
    }

    fs::path folder_;
    Cooker cooker_;
};

}  // namespace

int serveMcp(const fs::path& folder, std::istream& in, std::ostream& out) {
    Server server(folder);
    const auto send = [&](const Json& j) { out << j.dump(-1, ' ', false, Json::error_handler_t::replace) << "\n" << std::flush; };
    const auto fail = [&](const Json& id, int code, const std::string& what) { send({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", what}}}}); };
    for (std::string line; std::getline(in, line);) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        const Json message = Json::parse(line, nullptr, false);
        if (message.is_discarded()) {
            fail(nullptr, -32700, "No es JSON");
            continue;
        }
        if (!message.is_object() || !message.contains("method") || !message["method"].is_string()) {
            if (!message.is_object() || !message.contains("result")) fail(message.is_object() ? message.value("id", Json()) : Json(), -32600, "Petición no válida");
            continue;
        }
        const auto id = message.find("id");
        if (id == message.end()) continue;  // los avisos no se contestan
        try {
            send({{"jsonrpc", "2.0"}, {"id", *id}, {"result", server.answer(message)}});
        } catch (const std::out_of_range& e) {
            fail(*id, -32601, e.what());
        } catch (const std::exception& e) {
            fail(*id, -32602, e.what());
        }
    }
    return 0;
}
