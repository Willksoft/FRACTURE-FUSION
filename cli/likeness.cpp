// Medir el parecido de un modelo con una imagen y afinarlo, sin ventana.
#include "likeness.h"

#include "ff/cooker.h"
#include "ff/files.h"
#include "ff/likeness.h"
#include "ff/project_io.h"

#include <charconv>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace ff;

namespace {

struct Request {
    std::string project, output, node;
    std::vector<std::pair<std::string, likeness::View>> images;
    double seconds = 20;
    likeness::Cut cut = likeness::Cut::Auto;
};

Request parse(const std::vector<std::string>& args) {
    Request r;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const auto next = [&]() -> const std::string& {
            if (i + 1 >= args.size()) throw std::invalid_argument("Falta el valor de " + arg);
            return args[++i];
        };
        if (arg == "-o") r.output = next();
        else if (arg == "--node") r.node = next();
        else if (arg == "--ai-cutout") r.cut = likeness::Cut::Ai;
        else if (arg == "--side") {
            const std::string& name = next();
            const auto view = likeness::viewNamed(name);
            if (!view) throw std::invalid_argument("No conozco el lado «" + name + "»: es frente, lado, izquierda, atras o techo");
            if (r.images.empty()) throw std::invalid_argument("--side va detrás de su imagen");
            r.images.back().second = *view;
        } else if (arg == "--seconds") {
            const std::string& text = next();
            int value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc() || end != text.data() + text.size() || value < 1) throw std::invalid_argument("--seconds lleva un número entero, 1 o más");
            r.seconds = value;
        } else if (arg.starts_with("-")) throw std::invalid_argument("Opción desconocida: " + arg);
        else if (r.project.empty()) r.project = arg;
        else r.images.emplace_back(arg, likeness::View::Front);
    }
    if (r.project.empty()) throw std::invalid_argument("Falta el proyecto");
    if (r.images.empty()) throw std::invalid_argument("Falta la imagen de referencia");
    return r;
}

LoadedProject opened(const Request& r) {
    LoadedProject project = loadProject(fromUtf8(r.project));
    for (const auto& warning : project.warnings) std::cerr << "aviso: " << warning << "\n";
    return project;
}

NodeId chosen(const Graph& graph, const std::string& name) {
    if (name.empty()) {
        if (graph.displayNode() == kNoNode) throw std::runtime_error("El proyecto no tiene ningún nodo que mostrar");
        return graph.displayNode();
    }
    const Node* node = graph.findByName(name);
    if (!node) throw std::invalid_argument("No hay ningún nodo llamado «" + name + "»");
    return node->id;
}

int compare(const Request& r) {
    if (r.images.size() != 1) throw std::invalid_argument("«compara» mira una imagen cada vez");
    const LoadedProject project = opened(r);
    const NodeId node = chosen(project.graph, r.node);
    Cooker cooker;
    const CookResult result = cooker.cook(project.graph, node, std::filesystem::absolute(fromUtf8(r.project)).parent_path(), {}, 1);
    for (const auto& [id, report] : result.reports)
        if (report.state == NodeReport::State::Error) std::cerr << "error en «" << project.graph.find(id)->name << "»: " << report.message << "\n";
    if (!result.geometry) throw std::runtime_error("No se ha podido calcular el modelo");
    likeness::Options options;
    options.view = r.images[0].second;
    options.cut = r.cut;
    options.sheet = !r.output.empty();
    const likeness::Report report = likeness::compare(loadPicture(fromUtf8(r.images[0].first)), *result.geometry, options);
    std::cout << report.text();
    if (!r.output.empty()) {
        savePng(report.sheet, fromUtf8(r.output));
        std::cout << "Guardado: " << r.output << "\n";
    }
    return 0;
}

int adjust(const Request& r) {
    if (r.output.empty()) throw std::invalid_argument("Falta el proyecto de salida (-o)");
    LoadedProject project = opened(r);
    NodeId id = chosen(project.graph, r.node);
    if (project.graph.find(id)->type != "object" && r.node.empty()) {
        // Lo que se muestra suele ser una escena: se busca el objeto que lleva dentro.
        NodeId only = kNoNode;
        int count = 0;
        for (const NodeId other : project.graph.upstream(id))
            if (project.graph.find(other)->type == "object") only = other, ++count;
        if (count != 1) throw std::runtime_error(count ? "Hay varios «Objeto por piezas»: di cuál con --node" : "En el proyecto no hay ningún «Objeto por piezas» que ajustar");
        id = only;
    }
    if (project.graph.find(id)->type != "object") throw std::runtime_error("«" + project.graph.find(id)->name + "» no es un «Objeto por piezas»");
    std::vector<likeness::Target> targets;
    for (const auto& [file, view] : r.images) targets.push_back({loadPicture(fromUtf8(file)), view});
    likeness::FitOptions options;
    options.seconds = r.seconds;
    options.cut = r.cut;
    const auto fitted = likeness::fit(std::get<std::string>(project.graph.find(id)->params.at("parts")), targets, options);
    project.graph.setParam(id, "parts", fitted.parts);
    // Las rutas de sus archivos se guardan respecto a la carpeta nueva.
    saveProject(project.graph, fromUtf8(r.output));
    std::cout << std::fixed << std::setprecision(3) << "Silueta: de " << fitted.before << " a " << fitted.after << " en " << fitted.tries << " pruebas\n";
    for (const std::string& change : fitted.changes) std::cout << "  " << change << "\n";
    std::cout << "Guardado: " << r.output << "\n";
    return 0;
}

}  // namespace

bool isLikenessCommand(const std::string& command) { return command == "compara" || command == "ajusta"; }

int runLikeness(const std::vector<std::string>& args) {
    const Request r = parse(args);
    return args[0] == "compara" ? compare(r) : adjust(r);
}
