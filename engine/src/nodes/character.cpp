// Personajes y objetos animados de otros programas.
#include "ff/files.h"
#include "ff/texture.h"
#include "formats/usd_read.h"
#include "hash.h"
#include "nodes/nodes.h"

#include <cctype>
#include <cmath>
#include <list>
#include <mutex>
#include <utility>

namespace ff::nodes {
namespace {

/// Un archivo ya leído, listo para pedirle cualquier momento.
struct Character {
    std::unique_ptr<formats::Rig> rig;
    Geometry rest;
    formats::Placement placement;
    bool zUp = false;
    std::vector<std::string> warnings;

    Geometry at(size_t clip, double seconds) const {
        Geometry g = rest;
        const std::vector<Vec3> moved = rig->pose(clip, seconds);
        auto& points = g.editPositions();
        for (size_t i = 0; i < points.size(); ++i) {
            Vec3 p = moved[size_t(placement.source[i])];
            if (zUp) p = Vec3(p.x(), p.z(), -p.y());
            points[i] = (p - placement.center) * placement.scale;
        }
        return g;
    }
};

std::shared_ptr<const Character> load(const std::filesystem::path& path, const ImportOptions& wanted) {
    auto out = std::make_shared<Character>();
    ImportOptions options = wanted;
    std::vector<std::filesystem::path> files{path};
    options.warnings = &out->warnings;
    options.files = &files;
    try {
        const std::string bytes = readFile(path);
        std::string kind = toUtf8(path.extension());
        for (char& c : kind) c = char(std::tolower(uint8_t(c)));
        formats::Parts parts;
        if (kind == ".fbx") out->rig = formats::fbxRig(bytes, path, options, parts);
        else if (kind == ".glb" || kind == ".gltf") out->rig = formats::gltfRig(bytes, path, options, parts);
        else if (kind.starts_with(".usd")) out->rig = formats::usdRig(bytes, path, options, parts);
        else throw CookError("Los personajes se leen de archivos GLB, GLTF, FBX y USD");
        parts.placement = &out->placement;
        out->rest = formats::assemble(std::move(parts), options);
    } catch (const std::runtime_error& e) {
        rememberFiles(path, std::move(files));
        throw CookError(e.what());
    }
    // La imagen se queda pegada a la piel aunque el material se ponga después.
    keepRest(out->rest);
    out->zUp = options.zUp;
    rememberFiles(path, std::move(files));
    return out;
}

/// Los últimos personajes: leer el archivo en cada fotograma sería muy lento.
std::shared_ptr<const Character> cached(const CookContext& c, const std::filesystem::path& path, const ImportOptions& options) {
    static std::mutex mutex;
    static std::list<std::pair<uint64_t, std::shared_ptr<const Character>>> recent;
    const auto key = [&] {
        Hasher h;
        h.add(meshKey(c));
        h.add(uint64_t(options.weld | options.fit << 1 | options.zUp << 2));
        return h.value();
    };
    const std::lock_guard lock(mutex);
    const uint64_t wanted = key();
    for (auto it = recent.begin(); it != recent.end(); ++it)
        if (it->first == wanted) {
            recent.splice(recent.begin(), recent, it);
            return recent.front().second;
        }
    auto fresh = load(path, options);
    recent.emplace_front(key(), fresh);
    if (recent.size() > 4) recent.pop_back();
    return fresh;
}

Geometry importCharacter(CookContext& c) {
    const auto path = c.getPath("path");
    if (path.empty()) throw CookError("Elige un archivo");
    const auto character = cached(c, path, {.weld = c.getBool("weld"), .fit = c.getBool("fit"), .zUp = c.getString("up") == "z"});
    for (const auto& w : character->warnings) c.warn(w);
    const auto& clips = character->rig->clips;
    if (clips.empty()) {
        c.warn("El archivo no trae ninguna animación");
        return character->at(0, 0);
    }
    const auto clip = size_t(c.getInt("clip") - 1);
    if (clip >= clips.size()) throw CookError("El archivo solo trae " + std::to_string(clips.size()) + (clips.size() == 1 ? " animación" : " animaciones"));
    if (clips.size() > 1 && c.getBool("names")) {
        std::string names = "Animaciones:";
        for (size_t i = 0; i < clips.size() && i < 60; ++i) names += "\n" + std::to_string(i + 1) + ". " + clips[i].name;
        c.warn(std::move(names));
    }
    const double length = clips[clip].seconds;
    double t = (c.seconds() + c.getFloat("shift")) * c.getFloat("speed");
    if (length > 0 && c.getBool("loop")) t -= std::floor(t / length) * length;
    return character->at(clip, std::clamp(t, 0., length));
}

}  // namespace

void registerCharacter(Registry& registry) {
    registry.add({.id = "import_character", .label = "Importar personaje", .category = category::files,
                  .description = "Lee un personaje u objeto animado de un archivo GLB, GLTF, FBX o USD, con su esqueleto, sus gestos y sus materiales.",
                  .inputs = {},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileOpen),
                             ParamSpec::integer("clip", "Animación", 1, 1, 10).limits(1, 10000).tip("Un archivo puede traer varias, como andar y correr."),
                             ParamSpec::boolean("names", "Ver los nombres de las animaciones", false),
                             ParamSpec::real("speed", "Velocidad", 1, 0, 3).limits(-100, 100),
                             ParamSpec::real("shift", "Empieza en el segundo", 0, 0, 10).limits(-1e5, 1e5),
                             ParamSpec::boolean("loop", "Repetir", true),
                             ParamSpec::boolean("weld", "Soldar puntos repetidos", true)
                                 .tip("Desactívalo si se pegan partes que deberían separarse, como los labios."),
                             ParamSpec::boolean("fit", "Centrar y ajustar tamaño", false),
                             ParamSpec::choice("up", "En el archivo, arriba es", {{"y", "Y"}, {"z", "Z"}})},
                  .cook = importCharacter, .externalKey = meshKey, .usesTime = [](const ParamMap&) { return true; }});
}

}  // namespace ff::nodes
