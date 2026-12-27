// Línea de comandos: abre proyectos, los calcula, los exporta y los dibuja sin ventana.
#include "ff/cooker.h"
#include "ff/files.h"
#include "ff/obj_io.h"
#include "ff/project_io.h"
#include "ff/render/offscreen.h"

#include <charconv>
#include <iostream>
#include <map>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

using namespace ff;

namespace {

constexpr const char* kUsage =
    "Uso:\n"
    "  ffusion-cli nodes                              Lista los nodos y sus parámetros\n"
    "  ffusion-cli info PROYECTO                      Calcula cada nodo y muestra el resultado\n"
    "  ffusion-cli export PROYECTO -o SALIDA.obj      Exporta la geometría\n"
    "  ffusion-cli render PROYECTO -o SALIDA.png      Dibuja una imagen\n"
    "\n"
    "Opciones:\n"
    "  --node NOMBRE              Usa este nodo en lugar del que se muestra\n"
    "  --set NODO.PARÁMETRO=VALOR Cambia un valor sin tocar el proyecto (X,Y,Z en vectores)\n"
    "  --size ANCHOxALTO          Tamaño de la imagen (1280x720 si no se indica)\n"
    "  --pieces                   Pinta cada pieza de un color\n"
    "  --wire                     Dibuja también las aristas\n";

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <class T>
T parseNumber(std::string_view text) {
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size() || text.empty())
        throw UsageError("«" + std::string(text) + "» no es un número válido");
    return value;
}

struct Arguments {
    std::string command, project, output, node;
    std::vector<std::string> sets;
    int width = 1280, height = 720;
    bool pieces = false, wire = false;
};

Arguments parseArguments(const std::vector<std::string>& args) {
    if (args.empty()) throw UsageError("Falta indicar qué hacer");
    Arguments a;
    a.command = args[0];
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const auto next = [&]() -> const std::string& {
            if (i + 1 >= args.size()) throw UsageError("Falta el valor de " + arg);
            return args[++i];
        };
        if (arg == "-o") a.output = next();
        else if (arg == "--node") a.node = next();
        else if (arg == "--set") a.sets.push_back(next());
        else if (arg == "--pieces") a.pieces = true;
        else if (arg == "--wire") a.wire = true;
        else if (arg == "--size") {
            const std::string& size = next();
            const size_t x = size.find('x');
            if (x == std::string::npos) throw UsageError("El tamaño se escribe como 1280x720");
            a.width = parseNumber<int>(std::string_view(size).substr(0, x));
            a.height = parseNumber<int>(std::string_view(size).substr(x + 1));
        } else if (arg.starts_with("-")) throw UsageError("Opción desconocida: " + arg);
        else if (a.project.empty()) a.project = arg;
        else throw UsageError("Sobra «" + arg + "»");
    }
    return a;
}

ParamValue parseValue(const ParamSpec& spec, const std::string& text) {
    switch (spec.type) {
        case ParamType::Bool:
            if (text == "1" || text == "true" || text == "sí" || text == "si") return true;
            if (text == "0" || text == "false" || text == "no") return false;
            throw UsageError("«" + text + "» debe ser sí o no");
        case ParamType::Int: return parseNumber<int>(text);
        case ParamType::Float: return parseNumber<double>(text);
        case ParamType::Vector: {
            const size_t a = text.find(','), b = a == std::string::npos ? a : text.find(',', a + 1);
            if (b == std::string::npos) throw UsageError("«" + text + "» debe tener la forma X,Y,Z");
            const std::string_view view(text);
            return Vec3(parseNumber<float>(view.substr(0, a)), parseNumber<float>(view.substr(a + 1, b - a - 1)),
                        parseNumber<float>(view.substr(b + 1)));
        }
        default: return text;
    }
}

NodeId findNode(const Graph& graph, const std::string& name) {
    const Node* node = graph.findByName(name);
    if (!node) throw UsageError("No hay ningún nodo llamado «" + name + "»");
    return node->id;
}

void applySet(Graph& graph, const std::string& text) {
    const size_t equals = text.find('='), dot = text.rfind('.', equals);
    if (equals == std::string::npos || dot == std::string::npos)
        throw UsageError("«" + text + "» debe tener la forma nodo.parámetro=valor");
    const NodeId id = findNode(graph, text.substr(0, dot));
    const std::string param = text.substr(dot + 1, equals - dot - 1);
    const ParamSpec* spec = graph.typeOf(*graph.find(id)).findParam(param);
    if (!spec) throw UsageError("El nodo no tiene el parámetro «" + param + "»");
    graph.setParam(id, param, parseValue(*spec, text.substr(equals + 1)));
}

void listNodes() {
    for (const auto& type : Registry::builtin().types()) {
        std::cout << type->id << " — " << type->label << "\n    " << type->description << "\n";
        for (const ParamSpec& p : type->params) std::cout << "    " << p.name << ": " << p.label << "\n";
    }
}

int run(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::cout << kUsage;
        return 0;
    }
    const Arguments a = parseArguments(args);
    if (a.command == "nodes") {
        listNodes();
        return 0;
    }
    if (a.command != "info" && a.command != "export" && a.command != "render")
        throw UsageError("No existe la orden «" + a.command + "»");
    if (a.project.empty()) throw UsageError("Falta el proyecto");
    if (a.command != "info" && a.output.empty()) throw UsageError("Falta el archivo de salida (-o)");

    const auto path = fromUtf8(a.project);
    LoadedProject project = loadProject(path);
    for (const auto& warning : project.warnings) std::cerr << "aviso: " << warning << "\n";
    for (const auto& set : a.sets) applySet(project.graph, set);
    const NodeId target = a.node.empty() ? project.graph.displayNode() : findNode(project.graph, a.node);
    if (target == kNoNode) throw UsageError("El proyecto no tiene ningún nodo que mostrar");

    const CookResult result = Cooker().cook(project.graph, target, std::filesystem::absolute(path).parent_path());
    std::ostream& log = a.command == "info" ? std::cout : std::cerr;
    for (const auto& [id, report] : result.reports) {
        const std::string name = project.graph.find(id)->name;
        if (report.state == NodeReport::State::Error) log << "error en «" << name << "»: " << report.message << "\n";
        else if (report.state == NodeReport::State::Warning) log << "aviso en «" << name << "»: " << report.message << "\n";
        if (a.command == "info" && report.state != NodeReport::State::Blocked && report.state != NodeReport::State::Error)
            std::cout << name << ": " << report.points << " puntos, " << report.prims << " caras, " << report.milliseconds << " ms\n";
    }
    if (!result.geometry) throw std::runtime_error("No se ha podido calcular el resultado");

    if (a.command == "export") {
        saveObj(*result.geometry, fromUtf8(a.output));
    } else if (a.command == "render") {
        const RenderMesh mesh = buildRenderMesh(*result.geometry, {.color = a.pieces ? ColorMode::Pieces : ColorMode::Material});
        OffscreenRenderer renderer;
        OrbitCamera camera;
        camera.frame(mesh.bounds, float(a.width) / float(std::max(a.height, 1)));
        savePng(renderer.render(mesh, camera, a.width, a.height, {.wireframe = a.wire}), fromUtf8(a.output));
    }
    if (a.command != "info") std::cout << "Guardado: " << a.output << "\n";
    return 0;
}

std::vector<std::string> utf8Arguments([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
#ifdef _WIN32
    // Windows entrega los argumentos en la codificación local; se piden en Unicode.
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i) {
            const std::u8string text = std::filesystem::path(wide[i]).u8string();
            args.emplace_back(text.begin(), text.end());
        }
        LocalFree(wide);
    }
    return args;
#else
    return {argv + std::min(argc, 1), argv + argc};
#endif
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(utf8Arguments(argc, argv));
    } catch (const UsageError& e) {
        std::cerr << e.what() << "\n\n" << kUsage;
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
