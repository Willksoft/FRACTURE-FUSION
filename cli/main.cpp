// Línea de comandos: abre proyectos, los calcula, los exporta y los dibuja sin ventana.
#include "ff/cooker.h"
#include "ff/files.h"
#include "ff/library.h"
#include "ff/mesh_io.h"
#include "ff/project_io.h"
#include "ff/render/film_job.h"
#include "ff/render/offscreen.h"
#include "ff/render/path_tracer.h"
#include "ff/render/render_nodes.h"
#include "ff/script.h"
#include "ff/sequence.h"
#include "ff/sound.h"
#include "likeness.h"
#include "studio.h"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <map>
#include <optional>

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
    "  ffusion-cli export PROYECTO -o SALIDA.obj      Exporta la geometría (obj, glb, stl, ply, usda o abc), el humo (vdb) o la imagen (png, jpg, hdr, exr, avi o mp4)\n"
    "  ffusion-cli render PROYECTO -o SALIDA.png      Dibuja una imagen, o guarda la que se ha compuesto\n"
    "  ffusion-cli film PROYECTO -o SALIDA.mp4        Hace la película con luz realista (mp4, avi o imágenes). Si se corta, repite la orden y sigue por donde iba\n"
    "  ffusion-cli download                           Lista las luces, los materiales y los muebles que se pueden descargar\n"
    "  ffusion-cli download luz|material|mueble ID    Descarga uno de Poly Haven (polyhaven.com), gratuito y de dominio público\n"
    "  ffusion-cli guion GUION.txt -o PELÍCULA.ffp    Convierte un guion en una película en 3D (sin GUION, muestra un ejemplo)\n"
    "  ffusion-cli crea \"una taza roja\" -o P.ffp      Crea personas, objetos y sonidos con una frase (--proyecto P0.ffp, --lista)\n"
    "  ffusion-cli sonido \"trueno lejano\" -o S.wav    Hace un efecto de sonido o música desde cero (--variaciones N, --lista)\n"
    "  ffusion-cli trae PERSONAJE.glb -o P.ffp         Trae un personaje, un modelo, una imagen o un vídeo (--proyecto P0.ffp)\n"
    "  ffusion-cli efecto \"que arda\" --proyecto P.ffp   Pone un efecto a lo que se diga (--en NODO, --desde FOTOGRAMA)\n"
    "  ffusion-cli croma TOMA.mp4 -o P.ffp            Recorta una toma y la pone sobre un fondo (--fondo F.jpg) o sobre la escena (--proyecto P0.ffp)\n"
    "  ffusion-cli foto TAZA.jpg -o P.ffp             Hace un objeto en 3D con su foto (--lado, --atras, --techo, --alto METROS, --hueco o --macizo)\n"
    "  ffusion-cli idea \"una historia\" -o GUION.txt  Escribe un guion con IA (--guion ANTERIOR.txt para cambiarlo)\n"
    "  ffusion-cli cambia \"que sea de noche\" --proyecto P.ffp   Cambia una escena con IA\n"
    "  ffusion-cli mcp CARPETA                        Deja que Claude u otro ayudante haga y vea películas en esa carpeta (MCP)\n"
    "  ffusion-cli download ia                        Descarga la IA que funciona en el equipo, sin cuenta ni internet (3 GB)\n"
    "\n"
    "Parecido con una imagen:\n";
constexpr const char* kOptions =
    "\n"
    "Opciones:\n"
    "  --node NOMBRE              Usa este nodo en lugar del que se muestra\n"
    "  --set NODO.PARÁMETRO=VALOR Cambia un valor sin tocar el proyecto (X,Y,Z en vectores)\n"
    "  --frame N                  Fotograma de la animación (1 si no se indica)\n"
    "  --frames A-B               Varios fotogramas: en archivos numerados o, en usda, abc, avi y mp4, todos en uno\n"
    "  --size ANCHOxALTO          Tamaño de la imagen (1280x720 si no se indica)\n"
    "  --final                    Render final, con luces y materiales\n"
    "  --device auto|cpu|gpu      Dónde se calcula el render final: la tarjeta gráfica si la hay (auto), o el procesador\n"
    "  --quality borrador|normal|cine  Cuánto se esmera la película (normal si no se indica)\n"
    "  --part 1/3                 Hace solo una parte de la película, para repartirla entre ordenadores que comparten la carpeta.\n"
    "                             Cuando estén todas, repite la orden sin --part para juntarla\n"
    "  --samples N                Calidad del render final (32 si no se indica)\n"
    "  --no-denoise               No limpia con IA el grano del render final\n"
    "  --subtitles                Al exportar un vídeo, guarda al lado sus subtítulos (srt)\n"
    "  --allow-scripts            Ejecuta el código Python que traiga el proyecto\n"
    "  --extensions CARPETA       Carga los nodos en Python de esa carpeta\n"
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
    int firstFrame = 1, lastFrame = 1;
    int samples = 32;
    bool someFrames = false;
    FilmQuality quality = FilmQuality::Normal;
    int part = 1, parts = 1;
    bool pieces = false, wire = false, final = false, denoise = true, scripts = false, subtitles = false;
    RenderDevice device = RenderDevice::Auto;
    std::vector<std::string> extensions;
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
        else if (arg == "--frame") a.firstFrame = a.lastFrame = parseNumber<int>(next()), a.someFrames = true;
        else if (arg == "--frames") {
            const std::string& range = next();
            const size_t dash = range.find('-');
            if (dash == std::string::npos) throw UsageError("Los fotogramas se escriben como 1-120");
            a.firstFrame = parseNumber<int>(std::string_view(range).substr(0, dash));
            a.lastFrame = parseNumber<int>(std::string_view(range).substr(dash + 1));
            a.someFrames = true;
        } else if (arg == "--final") a.final = true;
        else if (arg == "--subtitles") a.subtitles = true;
        else if (arg == "--allow-scripts") a.scripts = true;
        else if (arg == "--extensions") a.extensions.push_back(next());
        else if (arg == "--no-denoise") a.denoise = false;
        else if (arg == "--device") {
            const std::string& name = next();
            if (name == "auto") a.device = RenderDevice::Auto;
            else if (name == "cpu") a.device = RenderDevice::Cpu;
            else if (name == "gpu") a.device = RenderDevice::Gpu;
            else throw UsageError("El dispositivo es auto, cpu o gpu");
        } else if (arg == "--samples") {
            a.samples = parseNumber<int>(next());
            if (a.samples < 1) throw UsageError("Hace falta al menos una muestra");
        } else if (arg == "--quality") {
            const auto quality = filmQualityNamed(next());
            if (!quality) throw UsageError("La calidad es borrador, normal o cine");
            a.quality = *quality;
        } else if (arg == "--part") {
            const std::string& part = next();
            const size_t bar = part.find('/');
            if (bar == std::string::npos) throw UsageError("La parte se escribe como 1/3: la primera de tres");
            a.part = parseNumber<int>(std::string_view(part).substr(0, bar));
            a.parts = parseNumber<int>(std::string_view(part).substr(bar + 1));
        } else if (arg == "--pieces") a.pieces = true;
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
    if (a.firstFrame < 1 || a.lastFrame < a.firstFrame) throw UsageError("Los fotogramas empiezan en 1 y van en orden");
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

/// Escribe el avance en el mismo renglón cuando cambia.
class ProgressLine {
public:
    void show(double part, const std::string& rest = {}) {
        const int percent = int(std::clamp(part, 0.0, 1.0) * 100);
        if (percent == last_ && rest.empty()) return;
        last_ = percent;
        std::cerr << "\r" << percent << " %" << rest << "   " << std::flush;
    }
    ~ProgressLine() {
        if (last_ >= 0) std::cerr << "\n";
    }

private:
    int last_ = -1;
};

int downloadAssets(const std::vector<std::string>& args) {
    if (args.size() == 1) {
        for (const auto& [kind, title] : {std::pair{"luz", "Luces"}, std::pair{"material", "Materiales"}, std::pair{"mueble", "Muebles y objetos"}}) {
            std::cout << title << "\n";
            for (const auto& a : library::catalog()) {
                if (a.kind != kind) continue;
                std::cout << "  " << a.id << " — " << a.name << " (" << (a.bytes + 500'000) / 1'000'000 << " MB)" << (library::installed(a.kind, a.id).empty() ? "" : ", descargado") << "\n";
            }
        }
        std::cout << "También vale cualquier otro de polyhaven.com, por su identificador.\n";
        return 0;
    }
    if (args.size() < 3) throw UsageError("Falta decir qué descargar: luz, material o mueble, y su identificador");
    for (size_t i = 2; i < args.size(); ++i) {
        {
            ProgressLine line;
            library::install(args[1], args[i], [&](double part) { line.show(part, "  " + args[i]); });
        }
        std::cout << "Descargado: " << toUtf8(library::installed(args[1], args[i])) << "\n";
    }
    return 0;
}

std::string howLong(double seconds) {
    const int64_t s = int64_t(seconds + 0.5);
    if (s < 60) return std::to_string(s) + " s";
    if (s < 3600) return std::to_string(s / 60) + " min " + std::to_string(s % 60) + " s";
    return std::to_string(s / 3600) + " h " + std::to_string(s / 60 % 60) + " min";
}

int makeFilm(const Arguments& a, const Graph& graph, NodeId target, const std::filesystem::path& folder) {
    FilmJobOptions options;
    options.image.width = a.width;
    options.image.height = a.height;
    options.image.quality = a.quality;
    options.output = fromUtf8(a.output);
    if (a.someFrames) options.first = a.firstFrame, options.last = a.lastFrame;
    options.part = a.part;
    options.parts = a.parts;
    options.subtitles = a.subtitles;
    FilmJob job(graph, target, folder, options);
    bool whole;
    {
        ProgressLine line;
        whole = job.run([&](const FilmJob::Progress& p) {
            std::string rest = "  " + std::to_string(p.done) + " de " + std::to_string(p.total) + " fotogramas";
            if (p.reused > 0) rest += " (" + std::to_string(p.reused) + " ya estaban)";
            if (p.joining) rest += ", guardando";
            else if (p.secondsLeft > 0) rest += ", quedan " + howLong(p.secondsLeft);
            line.show(double(p.done) / std::max(1, p.total), rest);
        });
    }
    if (whole) std::cout << "Guardado: " << a.output << "\n";
    else std::cout << "Parte " << a.part << " de " << a.parts << " terminada. Cuando estén todas, repite la orden sin --part para juntar la película\n";
    std::cout << "Los fotogramas están en " << toUtf8(job.folder()) << ": puedes borrar esa carpeta cuando ya no vayas a cambiar nada\n";
    return 0;
}

int run(const std::vector<std::string>& args) {
    if (!args.empty() && (args[0] == "--help" || args[0] == "-h")) {
        std::cout << kUsage << kLikenessUsage << kOptions;
        return 0;
    }
    registerRenderNodes();
    if (!args.empty() && isLikenessCommand(args[0])) {
        try {
            return runLikeness(args);
        } catch (const std::invalid_argument& e) {
            throw UsageError(e.what());
        }
    }
    if (const auto code = studioCommand(args)) return *code;
    if (!args.empty() && args[0] == "download") return downloadAssets(args);
    const Arguments a = parseArguments(args);
    for (const auto& folder : a.extensions)
        for (const auto& problem : loadExtensions(fromUtf8(folder))) std::cerr << "aviso: " << problem << "\n";
    if (a.command == "nodes") {
        listNodes();
        return 0;
    }
    if (a.command != "info" && a.command != "export" && a.command != "render" && a.command != "film")
        throw UsageError("No existe la orden «" + a.command + "»");
    if (a.project.empty()) throw UsageError("Falta el proyecto");
    if (a.command != "info" && a.output.empty()) throw UsageError("Falta el archivo de salida (-o)");

    const auto path = fromUtf8(a.project);
    LoadedProject project = loadProject(path);
    for (const auto& warning : project.warnings) std::cerr << "aviso: " << warning << "\n";
    project.graph.allowScripts(a.scripts);
    if (hasScripts(project.graph) && !a.scripts)
        std::cerr << "aviso: el proyecto trae código Python; para ejecutarlo, añade --allow-scripts\n";
    for (const auto& set : a.sets) applySet(project.graph, set);
    const NodeId target = a.node.empty() ? project.graph.displayNode() : findNode(project.graph, a.node);
    if (target == kNoNode) throw UsageError("El proyecto no tiene ningún nodo que mostrar");

    const auto folder = std::filesystem::absolute(path).parent_path();
    if (a.command == "film") return makeFilm(a, project.graph, target, folder);
    Cooker cooker;
    std::optional<OffscreenRenderer> renderer;
    OrbitCamera camera;
    const RenderMeshOptions look{.color = a.pieces ? ColorMode::Pieces : ColorMode::Material};
    if (a.command == "render") {
        // El encuadre es el del primer fotograma, para que no salte durante la animación.
        const CookResult start = cooker.cook(project.graph, target, folder, {}, 1);
        if (!a.final && !(start.geometry && start.geometry->picture)) renderer.emplace();
        if (start.geometry)
            camera.frame(buildRenderMesh(*start.geometry, look).bounds, float(a.width) / float(std::max(a.height, 1)));
    }
    std::optional<SequenceWriter> writer;
    if (a.command != "info") writer.emplace(fromUtf8(a.output), a.firstFrame, a.lastFrame, project.graph.timeline().fps);
    if (const std::string kind = extensionOf(fromUtf8(a.output)); writer && (kind == "avi" || kind == "mp4")) {
        // Antes de dibujar nada: si falta un sonido, mejor saberlo ya.
        const double fps = project.graph.timeline().fps, from = (a.firstFrame - 1) / fps, to = a.lastFrame / fps;
        const auto cues = between(soundtrack(project.graph, target, folder), from, to);
        const bool heard = std::any_of(cues.begin(), cues.end(), [](const SoundCue& cue) { return !cue.file.empty(); });
        if (heard) writer->sound(mix(cues, to - from));
        if (a.subtitles) {
            const auto place = fromUtf8(a.output).replace_extension(".srt");
            writeFileSafely(place, subtitles(cues, to - from));
            std::cout << "Guardado: " << toUtf8(place) << "\n";
        }
    } else if (a.subtitles) throw UsageError("Los subtítulos se guardan al exportar un vídeo avi o mp4");
    for (int frame = a.firstFrame; frame <= a.lastFrame; ++frame) {
        const CookResult result = cooker.cook(project.graph, target, folder, {}, frame);
        std::ostream& log = a.command == "info" ? std::cout : std::cerr;
        if (a.command == "info" && a.lastFrame > a.firstFrame) std::cout << "Fotograma " << frame << "\n";
        for (const auto& [id, report] : result.reports) {
            const std::string name = project.graph.find(id)->name;
            if (report.state == NodeReport::State::Error) log << "error en «" << name << "»: " << report.message << "\n";
            else if (report.state == NodeReport::State::Warning && frame == a.firstFrame)
                log << "aviso en «" << name << "»: " << report.message << "\n";
            if (a.command == "info" && report.state != NodeReport::State::Blocked && report.state != NodeReport::State::Error)
                std::cout << name << ": ";
            if (a.command == "info" && report.state != NodeReport::State::Blocked && report.state != NodeReport::State::Error) {
                if (report.width) std::cout << "imagen de " << report.width << "x" << report.height << ", " << report.milliseconds << " ms\n";
                else std::cout << report.points << " puntos, " << report.prims << " caras, " << report.milliseconds << " ms\n";
            }
        }
        if (!result.geometry) throw std::runtime_error("No se ha podido calcular el resultado");
        if (a.command == "info") continue;
        if (a.command == "export" || result.geometry->picture) writer->add(*result.geometry, frame);
        else if (a.final) {
            PathTracer tracer(result.geometry, camera, a.width, a.height, false, a.device);
            while (tracer.samples() < a.samples) tracer.addSample();
            if (frame == a.firstFrame) std::cout << "Calculado en: " << tracer.deviceName() << "\n";
            if (frame == a.firstFrame && a.device == RenderDevice::Gpu && !tracer.onGpu()) std::cerr << "aviso: " << tracer.gpuProblem() << "\n";
            writer->add(tracer.image(a.denoise), frame);
        } else writer->add(renderer->render(buildRenderMesh(*result.geometry, look), camera, a.width, a.height, {.wireframe = a.wire}), frame);
        if (!writer->oneFile()) std::cout << "Guardado: " << toUtf8(writer->file(frame)) << "\n";
    }
    if (writer) writer->finish();
    if (writer && writer->oneFile()) std::cout << "Guardado: " << a.output << "\n";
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
        std::cerr << e.what() << "\n\n" << kUsage << kLikenessUsage << kOptions;
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
