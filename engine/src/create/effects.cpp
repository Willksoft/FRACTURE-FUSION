// Traer archivos a la escena y ponerles efectos. Todo son nodos normales, que luego se retocan.
#include "ff/cooker.h"
#include "ff/create.h"
#include "ff/files.h"
#include "ff/picture.h"
#include "ff/sequence.h"
#include "ffmpeg.h"
#include "join.h"
#include "video.h"
#include "words.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ff::create {
namespace {

namespace fs = std::filesystem;
using words::hasAny;

float rightmost(const Graph& g) {
    float x = -200;
    for (const auto& [id, n] : g.nodes()) x = std::max(x, n.x);
    return x + 200;
}

/// Relativo a la carpeta del proyecto si está dentro, para poder mover el proyecto entero.
std::string stored(const fs::path& file, const fs::path& folder) {
    std::error_code e;
    const fs::path full = fs::weakly_canonical(file.is_absolute() || folder.empty() ? file : folder / file, e);
    if (!fs::is_regular_file(full, e)) throw std::runtime_error("No existe el archivo " + toUtf8(file));
    if (folder.empty()) return toUtf8(full);
    const fs::path inside = full.lexically_relative(fs::weakly_canonical(folder, e));
    return toUtf8((inside.empty() || *inside.begin() == ".." ? full : inside).generic_u8string());
}

NodeId put(Graph& g, std::string_view type, std::string_view name, float x, float y, const ParamMap& params = {}) {
    const NodeId id = g.addNode(type, x, y);
    if (!name.empty()) g.setName(id, name);
    for (const auto& [key, value] : params) g.setParam(id, key, value);
    return id;
}

struct Cooked {
    std::shared_ptr<const Geometry> geometry;
    std::string problem;
};

Cooked cooked(const Graph& g, NodeId id, const fs::path& folder, int frame = 1) {
    const CookResult r = Cooker().cook(g, id, folder, {}, frame);
    Cooked out{r.geometry, {}};
    for (const auto& [node, report] : r.reports)
        if (!report.message.empty() && (!r.geometry || node == id)) out.problem = report.message;
    return out;
}

bool isImage(const std::string& e) { return hasAny(e, {"png", "jpg", "jpeg", "bmp", "tga", "hdr", "exr", "webp", "pgm", "ppm"}); }
bool isClip(const std::string& e) { return hasAny(e, {"avi", "mp4", "mov", "mkv", "webm"}); }

NodeId picture(Graph& g, const fs::path& file, const fs::path& folder, float x, float y) {
    return put(g, "image_load", toUtf8(file.stem()), x, y, {{"path", stored(file, folder)}});
}

/// En un proyecto nuevo, la línea de tiempo toma la duración y el ritmo del vídeo.
void followClip(Graph& g, const fs::path& file, const fs::path& folder) {
    const VideoFrame first = readVideoFrame(playableVideo(file.is_absolute() || folder.empty() ? file : folder / file), 0);
    Timeline t;
    t.last = std::max(first.count, 1);
    if (first.fps >= 1 && first.fps <= 240) t.fps = int(std::lround(first.fps));
    g.setTimeline(t);
}

float toScreen(float v) { return v <= 0.0031308f ? 12.92f * std::max(v, 0.f) : 1.055f * std::pow(std::min(v, 1.f), 1 / 2.4f) - 0.055f; }

/// El color del plató, mirando los bordes de la toma. Nada si no es un fondo de color.
std::optional<Vec3> screenColor(const Picture& p) {
    std::array<std::vector<Vec3>, 3> found;  // rojo, verde, azul
    size_t total = 0;
    const auto look = [&](int x, int y) {
        const Vec3 linear = p.at(x, y).head<3>();
        const Vec3 c(toScreen(linear.x()), toScreen(linear.y()), toScreen(linear.z()));
        ++total;
        Eigen::Index top = 0;
        const float most = c.maxCoeff(&top), rest = (c.sum() - most) / 2;
        if (most > 0.2f && most - rest > 0.3f * most && c[(top + 1) % 3] < 0.82f * most && c[(top + 2) % 3] < 0.82f * most) found[size_t(top)].push_back(c);
    };
    const int edge = std::max(1, p.height / 40), step = std::max(1, p.width / 200);
    for (int y = edge / 2; y < p.height * 3 / 4; y += step)  // por debajo suele estar la persona
        for (const int x : {edge, p.width - 1 - edge}) look(std::clamp(x, 0, p.width - 1), y);
    for (int x = 0; x < p.width; x += step) look(x, std::min(edge, p.height - 1));
    auto& best = *std::max_element(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.size() < b.size(); });
    if (total == 0 || best.size() * 2 < total) return {};
    Vec3 middle;
    for (Eigen::Index k = 0; k < 3; ++k) {
        std::nth_element(best.begin(), best.begin() + std::ptrdiff_t(best.size() / 2), best.end(), [k](const Vec3& a, const Vec3& b) { return a[k] < b[k]; });
        middle[k] = best[best.size() / 2][k];
    }
    return middle;
}

/// Luz media de lo que se ve de una imagen.
Vec3 averageLight(const Picture& p) {
    Eigen::Vector4d sum = Eigen::Vector4d::Zero();
    for (const Vec4& c : p.color) sum += c.cwiseMin(4.f).cwiseMax(0.f).cast<double>();
    return (sum.head<3>() / std::max(sum.w(), 1e-6)).cast<float>();
}

/// Acerca la toma a la luz del fondo, sin llegar del todo: si no, se nota el recorte.
ParamMap matched(const Picture& front, const Picture& back) {
    const Vec3 a = averageLight(front).cwiseMax(1e-4f), b = averageLight(back).cwiseMax(1e-4f);
    const Vec3 weights(0.2126f, 0.7152f, 0.0722f);
    const float la = a.dot(weights), lb = b.dot(weights);
    Vec3 tint = ((b / lb).cwiseQuotient(a / la)).cwiseMax(0.5f).cwiseMin(2.f);
    for (Eigen::Index k = 0; k < 3; ++k) tint[k] = std::pow(tint[k], 0.3f);
    tint /= tint.dot(weights);
    return {{"exposure", double(std::clamp(0.45f * std::log2(lb / la), -1.8f, 0.7f))}, {"tint", tint}};
}

struct Recipe {
    const char* id;
    const char* example;
    std::initializer_list<std::string_view> words;
};
// El orden importa: «explota en llamas» es una explosión.
const Recipe kRecipes[] = {
    {"explotar", "que explote", {"explot*", "explosion", "estall*", "revient*", "reventar"}},
    {"desintegrar", "que se desintegre en ceniza", {"desintegr*", "ceniza*", "desvanec*", "desaparec*", "se deshac*", "se deshag*", "polvo"}},
    {"romper", "que se rompa en pedazos", {"romp*", "pedazos", "trozos", "anicos", "fractur*"}},
    {"fuego", "que arda", {"fuego", "arda", "arde", "ardiendo", "llama*", "quem*", "incendi*"}},
    {"aura", "aura de energía azul", {"aura", "energia", "magia", "magic*", "poder", "brillant*", "particulas", "destellos"}},
    {"chispas", "que suelte chispas", {"chispa*", "chispea*", "soldadura"}},
    {"humo", "que eche humo negro", {"humo", "humea*", "niebla", "vapor"}},
    {"holograma", "holograma verde", {"holograma*", "fantasma*", "proyeccion"}},
    {"oro", "de oro", {"oro", "dorad*"}},
    {"plata", "de metal cromado", {"plata", "metal*", "cromad*", "cromo", "acero", "robot*"}},
    {"hielo", "de hielo", {"hielo", "helad*", "congel*"}},
    {"cristal", "de cristal", {"cristal", "vidrio", "transparente"}},
    {"piedra", "de piedra", {"piedra", "estatua", "marmol", "petrific*"}},
};

}  // namespace

NodeId bring(Graph& graph, const fs::path& file, const fs::path& folder) {
    const std::string kind = extensionOf(file), name = toUtf8(file.stem()), path = stored(file, folder);
    Graph g = graph;
    const float x = rightmost(g);
    std::vector<NodeId> made;
    if (isImage(kind) || isClip(kind)) {
        const NodeId id = picture(g, file, folder, x, 0);
        if (const Cooked c = cooked(g, id, folder); !c.geometry) throw std::runtime_error(c.problem);
        if (graph.nodes().empty() && isClip(kind)) followClip(g, file, folder);
        if (g.displayNode() == kNoNode) g.setDisplayNode(id);
        graph = std::move(g);
        return id;
    }
    if (hasAny(kind, {"wav", "mp3", "flac", "ogg"})) {
        if (!g.registry().find("sound")) throw std::runtime_error("Esta versión no lee archivos de sonido");
        const NodeId id = put(g, "sound", name, x, 300, {{"file", path}});
        if (g.displayNode() != kNoNode) g.connect(g.displayNode(), id, 0);
        g.setDisplayNode(id);
        graph = std::move(g);
        return id;
    }
    std::vector<std::string> readers;
    if (kind == "abc") readers = {"import_alembic"};
    else if (kind == "vdb") readers = {"import_volume"};
    else if (hasAny(kind, {"glb", "gltf", "fbx", "usd", "usda", "usdc", "usdz"})) readers = {"import_character", "import_obj"};
    else if (hasAny(kind, {"obj", "stl", "ply"})) readers = {"import_obj"};
    else throw std::runtime_error("No se sabe leer «." + kind + "». Sirven glb, gltf, fbx, usd, obj, stl, ply, abc, vdb, imágenes y vídeos");

    NodeId id = kNoNode;
    std::string problem;
    std::shared_ptr<const Geometry> shape;
    for (const auto& reader : readers) {
        const NodeId now = put(g, reader, name, x, 0, {{"path", path}});
        if (g.typeOf(*g.find(now)).findParam("fit")) g.setParam(now, "fit", false);  // la medida se decide abajo
        const Cooked c = cooked(g, now, folder);
        if (c.geometry && (c.geometry->pointCount() > 0 || kind == "vdb")) {
            // Un modelo sin animación llega con un aviso: se lee mejor como malla.
            const bool last = reader == readers.back();
            if (id == kNoNode) id = now, shape = c.geometry;
            else if (c.problem.empty()) g.removeNode(id), id = now, shape = c.geometry, g.setName(id, name);
            else g.removeNode(now);
            if (c.problem.empty() || last) break;
            continue;
        }
        if (problem.empty()) problem = c.problem;
        g.removeNode(now);
    }
    if (id == kNoNode) throw std::runtime_error("No se ha podido leer " + toUtf8(file.filename()) + ". " + (problem.empty() ? "Está vacío" : problem));
    if (kind != "vdb" && kind != "abc") {
        // Muchos vienen en centímetros o con el centro en cualquier parte.
        const Bounds b = shape->bounds();
        const Vec3 size = b.max - b.min;
        const bool standing = size.y() > 1.2f * size.x() || size.y() > 1.6f * size.z();
        const float most = std::max(size.maxCoeff(), 1e-9f);
        const float scale = most < 0.25f || most > 6 || (standing && (size.y() < 0.5f || size.y() > 2.6f)) ? (standing ? 1.75f / std::max(size.y(), 1e-9f) : 1 / most) : 1;
        const Vec3 feet(b.center().x(), b.min.y(), b.center().z());
        if (scale != 1 || feet.norm() > 0.02f * most) {
            const NodeId t = put(g, "transform", "", x, 130, {{"uniform_scale", double(scale)}, {"translate", Vec3(-scale * feet)}});
            g.connect(id, t, 0);
            g.setName(id, "Archivo de " + name);
            g.setName(t, name);
            id = t;
        }
    }
    joinScene(g, scenePlace(graph), {id}, x, made);
    graph = std::move(g);
    return id;
}

bool vessel(std::string_view name) {
    std::string t = words::plain(name);
    for (char& c : t)
        if (c < 'a' || c > 'z') c = ' ';
    return hasAny(t, {"taza*", "tazon*", "jarr*", "vaso*", "cuenco*", "bol", "bowl", "copa*", "maceta*", "florero*", "mug", "cup", "vase"});
}

NodeId photos(Graph& graph, const Photos& photos, const fs::path& folder) {
    if (photos.front.empty()) throw std::runtime_error("Falta la foto de frente");
    ParamMap params;
    for (const auto& [name, file] : {std::pair("front", photos.front), std::pair("side", photos.side), std::pair("back", photos.back), std::pair("top", photos.top)}) {
        if (file.empty()) continue;
        if (!isImage(extensionOf(file))) throw std::runtime_error(toUtf8(file.filename()) + " no es una imagen");
        params[name] = stored(file, folder);
    }
    if (photos.height > 0) params["height"] = photos.height;
    params["hollow"] = photos.hollow.value_or(vessel(toUtf8(photos.front.stem())));
    Graph g = graph;
    const float x = rightmost(g);
    const NodeId id = put(g, "image_to_3d", toUtf8(photos.front.stem()), x, 0, params);
    if (const Cooked c = cooked(g, id, folder); !c.geometry || c.geometry->pointCount() == 0)
        throw std::runtime_error(c.problem.empty() ? "En la foto no se distingue un objeto" : c.problem);
    std::vector<NodeId> made;
    joinScene(g, scenePlace(graph), {id}, x, made);
    graph = std::move(g);
    return id;
}

NodeId subject(const Graph& graph, std::string_view request) {
    const std::string t = words::plain(request);
    NodeId found = kNoNode, brought = kNoNode, person = kNoNode;
    size_t longest = 0;
    for (const auto& [id, n] : graph.nodes()) {
        if ((n.type.starts_with("image_") && n.type != "image_to_3d") || n.type == "scene" || n.type == "film" || n.type == "foley" || n.type == "sound" || n.type == "voice") continue;
        if (n.type.starts_with("import_") || n.type == "image_to_3d") brought = id;
        if (n.type == "human" && person == kNoNode) person = id;
        std::string name = words::plain(n.name);
        std::replace(name.begin(), name.end(), '_', ' ');  // los nombres no llevan espacios
        if (name.size() > longest && words::has(t, name)) found = id, longest = name.size();
    }
    if (found == kNoNode) found = brought != kNoNode ? brought : person;
    if (found == kNoNode) return scenePlace(graph).shown;
    // Se sigue hasta el final de lo suyo: colocado y pintado, antes de unirse a lo demás.
    for (;;) {
        NodeId next = kNoNode;
        int users = 0;
        for (const auto& [id, n] : graph.nodes())
            for (const NodeId input : n.inputs)
                if (input == found) next = id, ++users;
        if (users != 1) return found;
        const std::string& type = graph.find(next)->type;
        if (!hasAny(type, {"transform", "material", "normals", "uv", "subdivide", "deform"})) return found;
        found = next;
    }
}

std::vector<std::string> effects() {
    std::vector<std::string> out;
    for (const Recipe& r : kRecipes) out.push_back(r.example);
    return out;
}

std::vector<NodeId> effect(Graph& graph, NodeId subject, std::string_view request, const fs::path& folder, int start) {
    const Node* node = graph.find(subject);
    if (!node) throw std::runtime_error("No existe lo que se quiere cambiar");
    const std::string t = words::plain(request);
    const Recipe* recipe = nullptr;
    for (const Recipe& r : kRecipes)
        if (!recipe && hasAny(t, r.words)) recipe = &r;
    if (!recipe) return {};
    const std::string what = recipe->id;
    std::optional<Vec3> tone;
    for (const std::string& w : words::split(t))
        if (!tone && w != "oro" && w != "plata") tone = words::color(w);

    // Lo que ocupa mientras se mueve.
    const int last = graph.timeline().last;
    start = std::clamp(start, 1, std::max(1, last));
    Bounds all;
    Bounds first;
    for (const int frame : {start, std::min(last, start + 24), std::min(last, start + 60)}) {
        const Cooked c = cooked(graph, subject, folder, frame);
        if (!c.geometry) throw std::runtime_error("«" + node->name + "» tiene un fallo: " + c.problem);
        if (c.geometry->picture || c.geometry->pointCount() == 0) throw std::runtime_error("Los efectos van sobre un objeto o un personaje en 3D, y «" + node->name + "» no lo es");
        const Bounds b = c.geometry->bounds();
        all.expand(b.min), all.expand(b.max);
        if (!first.valid()) first = b;
    }
    const float tall = std::max((first.max - first.min).maxCoeff(), 1e-4f);
    const double unit = tall / 1.75;  // las recetas están pensadas para una persona

    Graph g = graph;
    const std::string name = node->name;
    std::vector<NodeId> made;
    const float left = node->x, top = node->y + 130;
    float x = left, y = top, lowest = top;
    // Lo que va por separado se dibuja en columnas, para que la red se lea.
    const auto column = [&](float to) { x = left + to, y = top; };
    const auto after = [&](const char* type, const std::string& label, NodeId from, const ParamMap& params) {
        const NodeId id = put(g, type, label, x, y, params);
        if (from != kNoNode) g.connect(from, id, 0);
        made.push_back(id);
        y += 110;
        lowest = std::max(lowest, y);
        return id;
    };
    const auto paint = [&](NodeId from, const std::string& label, Vec3 color, double roughness, double metal, double glass, double light) {
        return after("material", label, from, {{"color", color}, {"roughness", roughness}, {"metal", metal}, {"glass", glass}, {"emission", light}});
    };
    const auto cloud = [&](NodeId from, const std::string& label, double smoke, double fire, Vec3 color, ParamMap more) {
        const Vec3 size = all.max - all.min;
        const Vec3 box(size.x() + 1.1f * tall, size.y() + 1.5f * tall, size.z() + 1.1f * tall);
        ParamMap p{{"resolution", 72}, {"center", Vec3(all.center().x(), all.min.y() + box.y() / 2, all.center().z())}, {"size", box}, {"smoke", smoke}, {"fire", fire}, {"rise", 7 * unit}, {"swirl", 0.4}, {"start_frame", start}, {"color", color}, {"opacity", 8 / unit}};
        for (auto& [k, v] : more) p[k] = v;
        return after("smoke", label, from, p);
    };
    const auto dust = [&](NodeId from, const std::string& label, ParamMap more) {
        ParamMap p{{"start_frame", start}, {"ground_height", double(all.min.y())}, {"seed", 3}};
        for (auto& [k, v] : more) p[k] = v;
        return after("particles", label, from, p);
    };
    NodeId result = subject;
    const auto together = [&](std::initializer_list<NodeId> list) {
        result = put(g, "merge", name + " con " + what, left, lowest);
        size_t k = 0;
        for (const NodeId id : list) g.connect(id, result, k++);
        made.push_back(result);
    };
    const auto broken = [&](int pieces, double push) {
        NodeId solid = subject;
        // Para romperse tiene que ser una sola pieza cerrada; un personaje no suele serlo.
        const NodeId test = put(g, "voronoi_fracture", "", x, y, {{"pieces", 4}});
        g.connect(solid, test, 0);
        const Cooked c = cooked(g, test, folder, start);
        g.removeNode(test);
        if (!c.geometry || !c.problem.empty()) solid = after("remesh", "Macizo de " + name, subject, {{"resolution", 90}});
        const NodeId cut = after("voronoi_fracture", "Trozos de " + name, solid, {{"pieces", pieces}, {"seed", 5}});
        const NodeId thrown = after("set_velocity", "Empujón", cut, {{"velocity", Vec3(0, float(push * 0.5), 0)}, {"random", push}, {"spin", Vec3(0, float(push * 20), 0)}});
        return after("rigid_bodies", "Caída de " + name, thrown, {{"start_frame", start}, {"ground_height", double(all.min.y())}});
    };

    if (what == "fuego") {
        column(-120);
        const NodeId fire = cloud(subject, "Fuego", 0.1, 1, Vec3(0.35f, 0.33f, 0.32f), {{"rise", 9 * unit}, {"cooling", 2.2}, {"soot", 0.9}, {"fade", 0.4}, {"uneven", 1.0}});
        column(120);
        const NodeId sparks = dust(subject, "Pavesas", {{"rate", 90.0}, {"velocity", Vec3(0, float(2.2 * unit), 0)}, {"spread", 0.9 * unit}, {"size", 0.012 * unit}, {"life", 1.6}, {"gravity", Vec3(0, float(1.5 * unit), 0)}, {"turbulence", 3 * unit}, {"drag", 1.5}});
        together({subject, fire, paint(sparks, "Brillo de las pavesas", Vec3(1, 0.55f, 0.22f), 0.6, 0, 0, 8)});
    } else if (what == "humo") {
        column(140);
        together({subject, cloud(subject, "Humo", 1, 0, tone.value_or(Vec3(0.7f, 0.7f, 0.7f)), {{"rise", 5 * unit}, {"fade", 0.25}})});
    } else if (what == "aura") {
        column(140);
        const NodeId light = dust(subject, "Energía", {{"rate", 4500.0}, {"velocity", Vec3(0, float(0.5 * unit), 0)}, {"outward", 0.35 * unit}, {"spread", 0.3 * unit}, {"size", 0.014 * unit}, {"life", 1.3}, {"gravity", Vec3(0, float(1.1 * unit), 0)}, {"turbulence", 3.5 * unit}, {"turbulence_size", 0.6 * unit}, {"drag", 1.6}, {"shrink", 1.0}});
        together({subject, paint(light, "Brillo de la energía", tone.value_or(Vec3(0.25f, 0.55f, 1)), 0.5, 0, 0, 10)});
    } else if (what == "chispas") {
        column(140);
        const NodeId sparks = dust(subject, "Chispas", {{"rate", 500.0}, {"outward", 1.8 * unit}, {"spread", 1.6 * unit}, {"size", 0.007 * unit}, {"life", 1.0}, {"bounce", 0.45}, {"drag", 0.3}, {"shrink", 0.8}});
        together({subject, paint(sparks, "Brillo de las chispas", tone.value_or(Vec3(1, 0.66f, 0.28f)), 0.5, 0, 0, 14)});
    } else if (what == "desintegrar") {
        const int fps = std::max(1, graph.timeline().fps), end = std::max(start + 1, std::min(last, start + int(std::lround(2.4 * fps))));
        const NodeId gone = after("delete", "Se deshace " + name, subject, {{"how", std::string("random")}, {"what", std::string("prims")}});
        g.setKey(gone, "amount", start, 0.0);
        g.setKey(gone, "amount", end, 1.0);
        x = left + 140;
        const NodeId ash = dust(gone, "Ceniza", {{"rate", 9000.0}, {"duration", end - start}, {"velocity", Vec3(float(0.5 * unit), float(0.35 * unit), 0)}, {"outward", 0.15 * unit}, {"spread", 0.3 * unit}, {"size", 0.011 * unit}, {"life", 2.4}, {"gravity", Vec3(0, float(0.35 * unit), 0)}, {"wind", Vec3(float(1.4 * unit), float(0.3 * unit), 0)}, {"turbulence", 3 * unit}, {"drag", 1.4}, {"shrink", 0.8}});
        together({gone, paint(ash, "Color de la ceniza", tone.value_or(Vec3(0.2f, 0.17f, 0.15f)), 0.95, 0, 0, 0)});
    } else if (what == "romper") {
        result = broken(70, 0.5 * unit);
    } else if (what == "explotar") {
        column(-220);
        const NodeId parts = broken(110, 7 * unit);
        column(0);
        const NodeId blast = cloud(subject, "Bola de fuego", 0.6, 1, Vec3(0.25f, 0.24f, 0.23f), {{"duration", 5}, {"expansion", 9.0}, {"cooling", 1.6}, {"soot", 1.4}});
        column(220);
        const NodeId sparks = dust(subject, "Metralla", {{"rate", 0.0}, {"burst", 900}, {"duration", 2}, {"outward", 5 * unit}, {"spread", 3 * unit}, {"size", 0.012 * unit}, {"life", 1.3}, {"drag", 0.6}});
        together({parts, blast, paint(sparks, "Brillo de la metralla", Vec3(1, 0.5f, 0.18f), 0.5, 0, 0, 12)});
    } else if (what == "holograma") {
        const Vec3 light = tone.value_or(Vec3(0.2f, 0.75f, 1));
        char lines[80];
        std::snprintf(lines, sizeof lines, "sin(@P.y * %.4g - @Time * 6) > 0", 2 * kPi * 30 / double(tall));
        // Las líneas se recortan por caras: hacen falta pequeñas.
        const size_t faces = cooked(g, subject, folder, start).geometry->primCount();
        int levels = 0;
        for (size_t n = faces; n < 60'000 && levels < 4; n *= 4) ++levels;
        const NodeId fine = levels ? after("subdivide", "Detalle", subject, {{"levels", levels}}) : subject;
        const NodeId stripes = after("delete", "Líneas", fine, {{"how", std::string("condition")}, {"what", std::string("prims")}, {"condition", std::string(lines)}});
        result = paint(stripes, "Luz del holograma", light, 0.4, 0, 0.6, 2.2);
    } else if (what == "oro") result = paint(subject, "Oro", Vec3(1, 0.72f, 0.3f), 0.22, 1, 0, 0);
    else if (what == "plata") result = paint(subject, "Metal", tone.value_or(Vec3(0.8f, 0.82f, 0.85f)), 0.14, 1, 0, 0);
    else if (what == "hielo") result = paint(subject, "Hielo", Vec3(0.78f, 0.92f, 1), 0.18, 0, 0.85, 0);
    else if (what == "cristal") result = paint(subject, "Cristal", tone.value_or(Vec3(0.96f, 0.98f, 0.98f)), 0.02, 0, 1, 0);
    else if (what == "piedra") result = paint(subject, "Piedra", tone.value_or(Vec3(0.55f, 0.53f, 0.5f)), 0.9, 0, 0, 0);

    insertAfter(g, subject, result, made);
    graph = std::move(g);
    return made;
}

NodeId chroma(Graph& graph, const fs::path& file, const fs::path& background, const fs::path& folder) {
    Graph g = graph;
    const float x = rightmost(g);
    const NodeId take = picture(g, file, folder, x, 0);
    const Cooked shot = cooked(g, take, folder);
    if (!shot.geometry || !shot.geometry->picture) throw std::runtime_error("No se ha podido leer la toma. " + shot.problem);
    const Picture& p = *shot.geometry->picture;
    if (graph.nodes().empty() && isClip(extensionOf(file))) followClip(g, file, folder);
    const std::string name = toUtf8(file.stem());

    NodeId front = kNoNode;
    if (const auto color = screenColor(p)) front = put(g, "image_key", "Croma de " + name, x, 120, {{"color", *color}});
    else front = put(g, "image_cutout", "Recorte de " + name, x, 120);  // sin plató, lo hace la IA del equipo
    g.connect(take, front, 0);

    NodeId back = kNoNode;
    if (!background.empty()) {
        const NodeId loaded = picture(g, background, folder, x + 220, 0);
        if (const Cooked c = cooked(g, loaded, folder); !c.geometry) throw std::runtime_error("No se ha podido leer el fondo. " + c.problem);
        back = put(g, "image_size", "Fondo al tamaño de la toma", x + 220, 120, {{"width", p.width}, {"height", p.height}, {"fit", std::string("fill")}});
        g.connect(loaded, back, 0);
    } else if (const Place at = scenePlace(graph); at.shown != kNoNode) {
        if (!g.registry().find("image_render")) throw std::runtime_error("Aquí no se puede renderizar la escena: indica un fondo");
        back = put(g, "image_render", "Escena de fondo", x + 220, 120, {{"width", p.width}, {"height", p.height}});
        g.connect(at.top, back, 0);
    } else
        back = put(g, "image_color", "Fondo", x + 220, 120, {{"width", p.width}, {"height", p.height}, {"color", Vec3(0.1f, 0.12f, 0.2f)}, {"gradient", true}, {"color_end", Vec3(0.45f, 0.42f, 0.5f)}});
    // La luz del fondo se mide en pequeño, para no esperar a un render entero.
    Graph trial = g;
    if (g.find(back)->type == "image_render") trial.setParam(back, "width", 96), trial.setParam(back, "height", std::max(1, 96 * p.height / p.width)), trial.setParam(back, "samples", 4);
    const Cooked person = cooked(g, front, folder), behind = cooked(trial, back, folder);
    if (person.geometry && person.geometry->picture && behind.geometry && behind.geometry->picture) {
        const NodeId light = put(g, "image_grade", "Igualar la luz de " + name, x, 200, matched(*person.geometry->picture, *behind.geometry->picture));
        g.connect(front, light, 0);
        front = light;
    }
    const NodeId both = put(g, "image_merge", name + " compuesta", x + 110, 320);
    g.connect(front, both, 0);
    g.connect(back, both, 1);
    g.setDisplayNode(both);
    graph = std::move(g);
    return both;
}

}  // namespace ff::create
