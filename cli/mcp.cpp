#include "mcp.h"

#include "ff/assistant.h"
#include "ff/cooker.h"
#include "ff/create.h"
#include "ff/likeness.h"
#include "ff/files.h"
#include "ff/foley.h"
#include "ff/image.h"
#include "ff/project_io.h"
#include "ff/render/path_tracer.h"
#include "ff/screenplay.h"
#include "ff/sequence.h"

#include <nlohmann/json.hpp>

#include <algorithm>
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
    list.push_back(tool("cambiar", "Cambia valores de los nodos. Cada cambio es {\"accion\":\"poner\",\"nodo\":...,\"dato\":...,\"valor\":...}, {\"accion\":\"clave\",\"nodo\":...,\"dato\":...,\"fotograma\":N,\"valor\":...} o {\"accion\":\"quitar\",\"nodo\":...}. También {\"accion\":\"nodo\",\"texto\":\"tipo\",\"nombre\":...,\"nodo\":\"va detrás de este, o vacío\"} para añadir cualquier nodo de buscar_nodos, {\"accion\":\"unir\",\"texto\":\"nodo que entrega\",\"nodo\":\"nodo que recibe\",\"valor\":N} para conectarlo a la entrada N y {\"accion\":\"ver\",\"nodo\":...} para elegir qué se ve. Si uno falla, no se aplica ninguno.",
                        {{"proyecto", kProject}, {"cambios", {{"type", "array"}, {"items", {{"type", "object"}}}}}}, {"proyecto", "cambios"}, false));
    list.push_back(tool("importar", "Trae a la escena un archivo que está en la carpeta: personaje o modelo (glb, gltf, fbx, usd, obj, stl, ply), animación (abc), humo (vdb), imagen o vídeo. Los modelos llegan de pie en el suelo y a tamaño real.",
                        {{"proyecto", kProject}, {"archivo", property("string", "Archivo dentro de la carpeta")}}, {"proyecto", "archivo"}, false));
    list.push_back(tool("foto_a_3d", "Hace un objeto en 3D con una o varias fotos suyas y lo pone en la escena, con los colores de las fotos. Fotos de un solo objeto, entero y sobre fondo liso. Con la de lado sale mucho mejor. Para algo con piezas limpias, usa modelar y corrígelo con comparar.",
                        {{"proyecto", kProject}, {"frente", property("string", "Imagen dentro de la carpeta")}, {"lado", property("string", "Vista de lado, con el frente hacia la izquierda")}, {"atras", property("string", "Vista de atrás")}, {"techo", property("string", "Vista desde arriba, con el frente abajo")}, {"alto", property("number", "Alto real en metros")}, {"hueco", property("boolean", "Vacío por dentro y abierto por arriba, como una taza")}}, {"proyecto", "frente"}, false));
    list.push_back(tool("comparar", "Mide cuánto se parece un nodo a una imagen de referencia, en metros, dice qué corregir y enseña una hoja: imagen, modelo, contornos y diferencias. Con ajustar, además afina los números de un objeto hecho con modelar y lo guarda.",
                        {{"proyecto", kProject}, {"nodo", property("string", "Objeto que se mira; vacío, lo que se ve")}, {"imagen", property("string", "Imagen dentro de la carpeta")}, {"lado", property("string", "frente (si no se indica), lado, izquierda, atras o techo")}, {"ajustar", property("boolean", "Afinar las medidas")}}, {"proyecto", "imagen"}, false));
    std::string known;
    for (const auto& e : create::effects()) known += (known.empty() ? "" : "; ") + e;
    list.push_back(tool("efecto", "Pone un efecto listo a un personaje u objeto: " + known + ". Vale añadir un color. Quedan nodos normales que se afinan con cambiar.",
                        {{"proyecto", kProject}, {"efecto", property("string", "Qué le pasa")}, {"nodo", property("string", "A quién; si no se indica, lo que nombre la frase o lo último importado")}, {"fotograma", property("integer", "Cuándo empieza; 1 si no se indica")}}, {"proyecto", "efecto"}, false));
    list.push_back(tool("croma", "Recorta una toma grabada sobre verde, azul o rojo (el color se detecta solo; sin plató, recorta a la persona con la IA del equipo) y la pone delante de un fondo o de la escena 3D del proyecto.",
                        {{"proyecto", kProject}, {"toma", property("string", "Vídeo o imagen dentro de la carpeta")}, {"fondo", property("string", "Imagen o vídeo de fondo; vacío para usar la escena 3D")}}, {"proyecto", "toma"}, false));
    list.push_back(tool("buscar_nodos", "Busca entre todos los nodos (modelado, simulación, personajes, composición de imagen...) y dice sus entradas y sus datos.",
                        {{"texto", property("string", "Qué se busca: humo, tela, desenfoque, seguir... Vacío: la lista entera, resumida")}}, {"texto"}, true));
    list.push_back(tool("exportar", "Guarda el resultado en la carpeta: imagen (png, jpg, exr), vídeo (avi, o mp4 si está ffmpeg) o modelo (glb, obj, stl, ply, usda, abc). El vídeo tarda lo que tarden sus fotogramas: prueba antes con pocos.",
                        {{"proyecto", kProject}, {"archivo", property("string", "Archivo que se guarda")}, {"desde", property("integer", "Primer fotograma; 1 si no se indica")}, {"hasta", property("integer", "Último; en imágenes y modelos, el primero, y en vídeos, el final")},
                         {"ancho", property("integer", "De 16 a 3840; 1280 si no se indica")}, {"alto", property("integer", "De 16 a 2160; 720 si no se indica")}, {"muestras", property("integer", "Calidad, de 1 a 512; 16 si no se indica")}, {"reemplazar", property("boolean", "Hace falta si el archivo ya existe")}}, {"proyecto", "archivo"}, false));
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
                    {"instructions", "Estudio de cine en 3D. Empieza con hacer_pelicula, crear, importar o croma; ponle un efecto si se pide; mira el resultado con ver_imagen y corrige con cambiar. Para lo que no tenga herramienta propia, buscar_nodos y cambiar llegan a todo el programa. Entrega con exportar."}};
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

    /// Para enseñarla: a lo sumo 1280 píxeles de lado.
    static Image small(const Image& in) {
        const int side = std::max(in.width, in.height), step = (side + 1279) / 1280;
        if (step <= 1) return in;
        Image out;
        out.width = in.width / step, out.height = in.height / step;
        out.width = std::max(out.width, 1), out.height = std::max(out.height, 1);
        out.rgba.resize(size_t(out.width) * size_t(out.height) * 4);
        for (int y = 0; y < out.height; ++y)
            for (int x = 0; x < out.width; ++x)
                for (int k = 0; k < 4; ++k) {
                    int sum = 0, count = 0;
                    for (int v = y * step; v < std::min(in.height, (y + 1) * step); ++v)
                        for (int u = x * step; u < std::min(in.width, (x + 1) * step); ++u) sum += in.rgba[(size_t(v) * size_t(in.width) + size_t(u)) * 4 + size_t(k)], ++count;
                    out.rgba[(size_t(y) * size_t(out.width) + size_t(x)) * 4 + size_t(k)] = uint8_t(sum / std::max(count, 1));
                }
        return out;
    }

    /// El archivo, siempre dentro de la carpeta y, si se pide, con la terminación que toca.
    fs::path file(const Json& a, const char* key, const char* ending = nullptr) const {
        const fs::path asked = fromUtf8(a.at(key).get<std::string>());
        if (asked.empty() || asked.is_absolute() || asked.has_root_name()) throw std::runtime_error("El archivo tiene que ser relativo a la carpeta de trabajo");
        const fs::path full = fs::weakly_canonical(folder_ / asked), inside = full.lexically_relative(folder_);
        if (inside.empty() || *inside.begin() == "..") throw std::runtime_error("El archivo está fuera de la carpeta de trabajo");
        if (ending && full.extension() != ending) throw std::runtime_error(std::string("El archivo tiene que terminar en ") + ending);
        return full;
    }
    void compare(const Json& a, Json& out) {
        const fs::path path = file(a, "proyecto", ".ffp");
        const Picture reference = loadPicture(file(a, "imagen"));
        const std::string side = a.value("lado", "frente"), who = a.value("nodo", "");
        const auto view = likeness::viewNamed(side);
        if (!view) throw std::runtime_error("No conozco el lado «" + side + "»: es frente, lado, izquierda, atras o techo");
        Graph g = opened(path);
        const Node* node = who.empty() ? g.find(g.displayNode()) : g.findByName(who);
        if (!node) throw std::runtime_error("No hay ningún nodo «" + who + "»");
        const NodeId id = node->id;
        std::string said;
        if (a.value("ajustar", false)) {
            if (node->type != "object") throw std::runtime_error("Solo se ajustan los objetos por piezas, los que hace modelar");
            const likeness::Target target{reference, *view};
            const auto fitted = likeness::fit(std::get<std::string>(node->params.at("parts")), std::span(&target, 1));
            g.setParam(id, "parts", fitted.parts);
            save(g, path);
            for (const auto& change : fitted.changes) said += change + "\n";
            said = (said.empty() ? "No había nada que afinar\n" : "Ajustado:\n" + said) + "\n";
        }
        const CookResult made = cooker_.cook(g, id, path.parent_path(), {}, 1);
        if (!made.geometry) throw std::runtime_error("No se ha podido calcular el modelo");
        likeness::Options options;
        options.view = *view;
        const likeness::Report report = likeness::compare(reference, *made.geometry, options);
        out.push_back(text(said + report.text()));
        out.push_back(image(small(report.sheet)));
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

    std::string exported(const Json& a) {
        const fs::path path = file(a, "proyecto", ".ffp"), to = file(a, "archivo");
        const std::string kind = extensionOf(to);
        const auto among = [&](std::initializer_list<const char*> list) { return std::find(list.begin(), list.end(), kind) != list.end(); };
        const bool clip = among({"avi", "mp4"}), still = among({"png", "jpg", "exr", "hdr"}), shape = among({"glb", "obj", "stl", "ply", "usda", "abc", "vdb"});
        if (!clip && !still && !shape) throw std::runtime_error("No se sabe guardar «." + kind + "»");
        const Graph g = opened(path);
        const int last = std::max(1, g.timeline().last), from = whole(a, "desde", 1, 1, last), until = whole(a, "hasta", clip ? last : from, from, last);
        const int width = whole(a, "ancho", 1280, 16, 3840), height = whole(a, "alto", 720, 16, 2160), samples = whole(a, "muestras", 16, 1, 512);
        fs::create_directories(to.parent_path());
        SequenceWriter writer(to, from, until, g.timeline().fps);
        const auto replace = a.find("reemplazar");
        if (replace == a.end() || !replace->is_boolean() || !replace->get<bool>())
            for (int f = from; f <= until; ++f)
                if (fs::exists(writer.file(f))) throw std::runtime_error("Ya existe " + toUtf8(writer.file(f).filename()) + ". Elige otro nombre o pide reemplazarlo");
        OrbitCamera camera;
        for (int f = from; f <= until; ++f) {
            const CookResult made = cooker_.cook(g, g.displayNode(), path.parent_path(), {}, f);
            if (!made.geometry) {
                for (const auto& [id, report] : made.reports)
                    if (report.state == NodeReport::State::Error) throw std::runtime_error(g.find(id)->name + ": " + report.message);
                throw std::runtime_error("No hay nada que guardar");
            }
            if (shape || made.geometry->picture) writer.add(*made.geometry, f);
            else if (kind == "exr" || kind == "hdr") throw std::runtime_error("Para guardar una escena en EXR o HDR, añade antes un nodo image_render");
            else {
                if (f == from) camera.frame(made.geometry->bounds(), float(width) / float(height));
                PathTracer tracer(made.geometry, camera, width, height, false, RenderDevice::Auto);
                for (int i = 0; i < samples; ++i) tracer.addSample();
                writer.add(tracer.image(), f);
            }
        }
        writer.finish();
        return "Guardado: " + toUtf8(writer.file(from).filename()) + (until > from ? ", fotogramas " + std::to_string(from) + " a " + std::to_string(until) : "");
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
            for (const auto& line : assistant::apply(g, changes.dump(), path.parent_path())) list += line + "\n";
            save(g, path);
            out.push_back(text(list.empty() ? "Sin cambios" : list));
        } else if (name == "importar") {
            const fs::path path = file(a, "proyecto", ".ffp"), what = file(a, "archivo");
            Graph g = opened(path, true);
            const NodeId made = create::bring(g, what, path.parent_path());
            save(g, path);
            out.push_back(text("Importado: " + g.find(made)->name + "\n" + assistant::describe(g)));
        } else if (name == "foto_a_3d") {
            const fs::path path = file(a, "proyecto", ".ffp");
            const auto photo = [&](const char* key) { return a.contains(key) && a[key].is_string() && !a[key].get<std::string>().empty() ? file(a, key) : fs::path(); };
            Graph g = opened(path, true);
            const NodeId made = create::photos(g, {file(a, "frente"), photo("lado"), photo("atras"), photo("techo"), a.contains("alto") && a["alto"].is_number() ? a["alto"].get<double>() : 0,
                                                a.contains("hueco") && a["hueco"].is_boolean() ? std::optional(a["hueco"].get<bool>()) : std::nullopt}, path.parent_path());
            save(g, path);
            out.push_back(text("Creado: " + g.find(made)->name + ". Míralo con ver_imagen.\n" + assistant::describe(g)));
        } else if (name == "comparar") {
            compare(a, out);
        } else if (name == "efecto") {
            const fs::path path = file(a, "proyecto", ".ffp");
            Graph g = opened(path);
            const Json change = {{"accion", "efecto"}, {"texto", a.at("efecto")}, {"nodo", a.value("nodo", Json(""))}, {"fotograma", whole(a, "fotograma", 1, 1, 1'000'000)}};
            assistant::apply(g, Json::array({change}).dump(), path.parent_path());
            save(g, path);
            out.push_back(text("Hecho. Míralo con ver_imagen en varios fotogramas.\n" + assistant::describe(g)));
        } else if (name == "croma") {
            const fs::path path = file(a, "proyecto", ".ffp"), take = file(a, "toma");
            const bool behind = a.contains("fondo") && a["fondo"].is_string() && !a["fondo"].get<std::string>().empty();
            Graph g = opened(path, true);
            create::chroma(g, take, behind ? file(a, "fondo") : fs::path(), path.parent_path());
            save(g, path);
            out.push_back(text("Hecho. Míralo con ver_imagen.\n" + assistant::describe(g)));
        } else if (name == "buscar_nodos") {
            const std::string what = a.value("texto", "");
            const std::string found = assistant::nodeGuide(what, what.empty());
            out.push_back(text(found.empty() ? "No hay ningún nodo así. Con el texto vacío sale la lista entera" : found));
        } else if (name == "exportar") {
            out.push_back(text(exported(a)));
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
                out.push_back(image(small(made.geometry->picture->image())));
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
