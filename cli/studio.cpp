// Estudio: del guion a la película, objetos y personas al momento, y sonidos.
#include "studio.h"

#include "mcp.h"

#include "ff/assistant.h"
#include "ff/files.h"
#include "ff/foley.h"
#include "ff/project_io.h"
#include "ff/screenplay.h"

#include <cstdio>
#include <charconv>
#include <optional>
#include <iostream>

using namespace ff;

namespace {

struct Options {
    std::vector<std::string> plain;
    std::string output, base, script, picture, who, back;
    std::string side, rear, above;
    double height = 0;
    std::optional<bool> hollow;
    int frame = 1;
    int variations = 1;
    bool list = false, plan = false, ai = false;
};

Options parse(const std::vector<std::string>& args) {
    Options o;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto next = [&]() -> const std::string& {
            if (++i >= args.size()) throw std::runtime_error("Falta un valor detrás de " + args[i - 1]);
            return args[i];
        };
        if (args[i] == "-o") o.output = next();
        else if (args[i] == "--proyecto") o.base = next();
        else if (args[i] == "--guion") o.script = next();
        else if (args[i] == "--imagen") o.picture = next();
        else if (args[i] == "--en") o.who = next();
        else if (args[i] == "--fondo") o.back = next();
        else if (args[i] == "--lado") o.side = next();
        else if (args[i] == "--atras") o.rear = next();
        else if (args[i] == "--techo") o.above = next();
        else if (args[i] == "--hueco") o.hollow = true;
        else if (args[i] == "--macizo") o.hollow = false;
        else if (args[i] == "--alto") {
            const std::string& n = next();
            const auto [end, error] = std::from_chars(n.data(), n.data() + n.size(), o.height);
            if (error != std::errc() || end != n.data() + n.size() || !(o.height > 0 && o.height <= 1000)) throw std::runtime_error("«" + n + "» no es un alto válido: van metros, con punto (0.1)");
        }
        else if (args[i] == "--desde") {
            const std::string& n = next();
            o.frame = !n.empty() && n.find_first_not_of("0123456789") == std::string::npos && n.size() < 7 ? std::stoi(n) : 0;
            if (o.frame < 1) throw std::runtime_error("«" + n + "» no es un fotograma válido");
        }
        else if (args[i] == "--ia") o.ai = true;
        else if (args[i] == "--variaciones") {
            const std::string& n = next();
            o.variations = n.find_first_not_of("0123456789") == std::string::npos && n.size() < 5 ? std::stoi(n) : 0;
            if (o.variations < 1) throw std::runtime_error("«" + n + "» no es un número de variaciones válido");
        } else if (args[i] == "--lista") o.list = true;
        else if (args[i] == "--planos") o.plan = true;
        else o.plain.push_back(args[i]);
    }
    return o;
}

std::string joined(const std::vector<std::string>& list) {
    std::string out;
    for (const auto& w : list) out += (out.empty() ? "" : " ") + w;
    return out;
}

int film(const Options& o) {
    std::string text(screenplay::sample());
    if (!o.plain.empty()) {
        text = readFile(fromUtf8(o.plain[0]));
        if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    } else if (o.output.empty()) {
        std::cout << text;
        return 0;
    }
    const auto made = screenplay::direct(screenplay::read(text));
    for (const auto& note : made.notes) std::cerr << "aviso: " << note << "\n";
    if (o.plan || o.output.empty())
        for (const auto& s : made.shots) std::printf("%d  %6.2f s  %5.2f s  %-14s %s\n", s.scene + 1, s.from, s.seconds, s.entry.c_str(), s.name.c_str());
    if (o.output.empty()) return 0;
    saveProject(made.graph, fromUtf8(o.output));
    std::printf("Guardado: %s (%zu planos, %.1f segundos, %zu nodos)\n", o.output.c_str(), made.shots.size(), made.seconds, made.graph.nodes().size());
    return 0;
}

int add(const Options& o) {
    if (o.list) {
        for (const auto& name : create::objects()) std::cout << name << "\n";
        return 0;
    }
    if (o.plain.empty() || o.output.empty()) throw std::runtime_error("Uso: ffusion-cli crea \"una mujer mayor con abrigo rojo y una taza azul\" -o PROYECTO.ffp");
    Graph graph;
    if (!o.base.empty()) graph = loadProject(fromUtf8(o.base)).graph;
    std::vector<NodeId> made;
    if (!o.ai && o.picture.empty()) made = create::add(graph, joined(o.plain));
    if (made.empty()) {
        const auto settings = assistant::fromEnvironment();
        if (!o.ai && o.picture.empty() && settings.service == assistant::Service::Local && !assistant::installed())
            throw std::runtime_error("No he entendido qué crear. Con «ffusion-cli crea --lista» se ven los objetos conocidos; con la IA («ffusion-cli download ia») se puede pedir cualquier cosa");
        std::cerr << "Lo modela la IA...\n";
        made.push_back(create::add(graph, assistant::model(settings, joined(o.plain), fromUtf8(o.picture))));
    }
    for (const NodeId id : made) std::cout << graph.find(id)->name << "\n";
    saveProject(graph, fromUtf8(o.output));
    std::cout << "Guardado: " << o.output << "\n";
    return 0;
}

/// Guarda el proyecto que se ha cambiado: donde se pida o, si no, donde estaba.
int saved(const Graph& graph, const std::string& output) {
    saveProject(graph, fromUtf8(output));
    std::cout << "Guardado: " << output << "\n";
    return 0;
}

/// Trae un archivo, pone un efecto o compone una toma con croma. Se pueden encadenar:
/// «trae personaje.glb -o P.ffp» y después «efecto "que arda" --proyecto P.ffp».
int bring(const Options& o, const std::string& order) {
    const std::string output = o.output.empty() ? o.base : o.output;
    if (o.plain.empty() || output.empty() || (order == "efecto" && o.base.empty()))
        throw std::runtime_error(order == "trae"   ? "Uso: ffusion-cli trae personaje.glb [--proyecto P.ffp] [-o P.ffp]"
                                 : order == "croma" ? "Uso: ffusion-cli croma toma.mp4 [--fondo ciudad.jpg] [--proyecto P.ffp] [-o P.ffp]"
                                                    : "Uso: ffusion-cli efecto \"que arda\" --proyecto P.ffp [--en Personaje] [--desde 24] [-o OTRO.ffp]");
    Graph graph;
    if (!o.base.empty()) graph = loadProject(fromUtf8(o.base)).graph;
    const auto folder = std::filesystem::absolute(fromUtf8(output)).parent_path();
    const auto here = [](const std::string& name) { return name.empty() ? std::filesystem::path() : std::filesystem::absolute(fromUtf8(name)); };
    if (order == "efecto") {
        const std::string what = joined(o.plain);
        const NodeId who = create::subject(graph, o.who.empty() ? what : o.who);
        if (who == kNoNode) throw std::runtime_error("No hay nada en 3D a lo que ponerle el efecto");
        const std::string name = graph.find(who)->name;
        if (create::effect(graph, who, what, folder, o.frame).empty()) {
            std::string known;
            for (const auto& e : create::effects()) known += "\n  " + e;
            throw std::runtime_error("No conozco ese efecto. Hay:" + known);
        }
        std::cout << name << ": " << what << "\n";
    } else {
        const NodeId made = order == "trae" ? create::bring(graph, here(o.plain[0]), folder) : create::chroma(graph, here(o.plain[0]), here(o.back), folder);
        std::cout << graph.find(made)->name << "\n";
    }
    return saved(graph, output);
}

int photo(const Options& o) {
    const std::string output = o.output.empty() ? o.base : o.output;
    if (o.plain.size() != 1 || output.empty())
        throw std::runtime_error("Uso: ffusion-cli foto FRENTE.jpg [--lado L.jpg] [--atras A.jpg] [--techo T.jpg] [--alto METROS] [--hueco | --macizo] [--proyecto P.ffp] [-o P.ffp]");
    Graph graph;
    if (!o.base.empty()) graph = loadProject(fromUtf8(o.base)).graph;
    const auto here = [](const std::string& name) { return name.empty() ? std::filesystem::path() : std::filesystem::absolute(fromUtf8(name)); };
    const NodeId made = create::photos(graph, {here(o.plain[0]), here(o.side), here(o.rear), here(o.above), o.height, o.hollow}, std::filesystem::absolute(fromUtf8(output)).parent_path());
    std::cout << graph.find(made)->name << "\n";
    return saved(graph, output);
}

int idea(const Options& o) {
    if (o.plain.empty()) throw std::runtime_error("Uso: ffusion-cli idea \"una nieta descubre que su abuelo fue astronauta\" -o GUION.txt [--guion ANTERIOR.txt]");
    const std::string text = assistant::writeScript(assistant::fromEnvironment(), joined(o.plain), o.script.empty() ? "" : readFile(fromUtf8(o.script)));
    if (o.output.empty()) std::cout << text;
    else {
        writeFileSafely(fromUtf8(o.output), text);
        std::cout << "Guardado: " << o.output << "\n";
    }
    return 0;
}

int change(const Options& o) {
    if (o.plain.empty() || o.base.empty()) throw std::runtime_error("Uso: ffusion-cli cambia \"haz que sea de noche\" --proyecto P.ffp [-o OTRO.ffp]");
    Graph graph = loadProject(fromUtf8(o.base)).graph;
    for (const auto& line : assistant::edit(assistant::fromEnvironment(), graph, joined(o.plain), {}, std::filesystem::absolute(fromUtf8(o.base)).parent_path())) std::cout << line << "\n";
    const std::string& output = o.output.empty() ? o.base : o.output;
    saveProject(graph, fromUtf8(output));
    std::cout << "Guardado: " << output << "\n";
    return 0;
}

int downloadAi() {
    if (!assistant::installed()) {
        std::printf("Se descargan %.1f GB: Qwen3-VL 4B (licencia Apache 2.0) y llama.cpp (MIT)\n", double(assistant::installBytes()) / 1e9);
        int last = -1;
        assistant::install([&](double part) {
            if (const int now = int(part * 100); now != last) std::cerr << "\r" << (last = now) << " %  " << std::flush;
        });
        std::cerr << "\n";
    }
    std::cout << "La IA del equipo está lista\n";
    return 0;
}

int sound(const Options& o) {
    if (o.list) {
        for (const auto& k : foley::kinds()) std::cout << k.id << " — " << k.label << "\n";
        return 0;
    }
    if (o.plain.empty() || o.output.empty()) throw std::runtime_error("Uso: ffusion-cli sonido \"explosión enorme lejos\" -o SALIDA.wav [--variaciones 20]");
    auto effect = foley::describe(joined(o.plain));
    if (!effect) throw std::runtime_error("No sé hacer ese sonido. Con «ffusion-cli sonido --lista» se ven todos");
    const auto path = fromUtf8(o.output);
    for (int i = 0; i < o.variations; ++i) {
        effect->seed = i + 1;
        auto file = path;
        if (o.variations > 1) file.replace_filename(fromUtf8(toUtf8(path.stem()) + "-" + std::to_string(i + 1) + toUtf8(path.extension())));
        const Sound s = foley::make(*effect);
        foley::saveWav24(s, file);
        std::printf("Guardado: %s (%.1f segundos)\n", toUtf8(file).c_str(), s.seconds());
    }
    return 0;
}

}  // namespace

std::optional<int> studioCommand(const std::vector<std::string>& args) {
    if (args.empty()) return {};
    if (args[0] == "guion") return film(parse(args));
    if (args[0] == "crea") return add(parse(args));
    if (args[0] == "trae" || args[0] == "efecto" || args[0] == "croma") return bring(parse(args), args[0]);
    if (args[0] == "foto") return photo(parse(args));
    if (args[0] == "idea") return idea(parse(args));
    if (args[0] == "cambia") return change(parse(args));
    if (args[0] == "mcp") return serveMcp(args.size() > 1 ? fromUtf8(args[1]) : std::filesystem::current_path(), std::cin, std::cout);
    if (args[0] == "download" && args.size() == 2 && args[1] == "ia") return downloadAi();
    if (args[0] == "sonido") return sound(parse(args));
    return {};
}
