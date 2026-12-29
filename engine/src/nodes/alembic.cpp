// Nodo «Importar Alembic»: animación ya calculada en otro programa.
#include "formats/alembic.h"
#include "hash.h"
#include "nodes/nodes.h"

#include <cmath>
#include <list>
#include <mutex>

namespace ff::nodes {
namespace {

/// Los últimos archivos se quedan abiertos: buscar en ellos cada fotograma es lo caro.
std::shared_ptr<const formats::AbcFile> opened(const std::filesystem::path& path, uint64_t stamp) {
    static std::mutex mutex;
    static std::list<std::pair<uint64_t, std::shared_ptr<const formats::AbcFile>>> recent;
    const std::lock_guard lock(mutex);
    for (auto it = recent.begin(); it != recent.end(); ++it)
        if (it->first == stamp) {
            recent.splice(recent.begin(), recent, it);
            return recent.front().second;
        }
    recent.emplace_front(stamp, std::make_shared<const formats::AbcFile>(path));
    if (recent.size() > 4) recent.pop_back();
    return recent.front().second;
}

Geometry importAlembic(CookContext& c) {
    const auto path = c.getPath("path");
    if (path.empty()) throw CookError("Elige un archivo");
    try {
        const auto file = opened(path, filesKey(c, {"path"}));
        const double length = file->end() - file->start();
        double t = (c.seconds() + c.getFloat("shift")) * c.getFloat("speed");
        if (length > 0 && c.getBool("loop")) t -= std::floor(t / length) * length;
        Geometry g = file->at(file->start() + std::clamp(t, 0., length), [&](std::string text) { c.warn(std::move(text)); });
        SceneSettings scene = SceneSettings::of(g);
        const auto scale = float(c.getFloat("scale"));
        const bool zUp = c.getString("up") == "z";
        const auto place = [&](const Vec3& p) -> Vec3 { return (zUp ? Vec3(p.x(), p.z(), -p.y()) : p) * scale; };
        if (g.pointCount() && (zUp || scale != 1)) {
            for (Vec3& p : g.editPositions()) p = place(p);
            if (g.points.has(attr::size))
                for (float& s : g.points.edit<float>(attr::size)) s *= scale;
        }
        if (scene.hasCamera) {
            scene.camera = place(scene.camera);
            scene.target = place(scene.target);
            if (c.getBool("camera")) scene.store(g);
            else g.detail = Geometry().detail;
        }
        return g;
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
}

}  // namespace

void registerAlembic(Registry& registry) {
    registry.add({.id = "import_alembic", .label = "Importar Alembic", .category = category::files,
                  .description = "Lee una animación ya calculada (.abc) de Blender, Maya, Houdini o Cinema 4D: mallas, partículas y cámara. Cada objeto llega como una pieza.",
                  .inputs = {},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileOpen),
                             ParamSpec::real("speed", "Velocidad", 1, 0, 3).limits(-100, 100),
                             ParamSpec::real("shift", "Empieza en el segundo", 0, 0, 10).limits(-1e5, 1e5),
                             ParamSpec::boolean("loop", "Repetir", false),
                             ParamSpec::real("scale", "Escala", 1, 0.01, 10).limits(1e-6, 1e6).tip("Los archivos de Maya y Cinema 4D suelen venir en centímetros: prueba con 0.01."),
                             ParamSpec::choice("up", "En el archivo, arriba es", {{"y", "Y"}, {"z", "Z"}}),
                             ParamSpec::boolean("camera", "Traer la cámara", true).tip("Se usa en el render final si no se pone otra en «Escena».")},
                  .cook = importAlembic, .externalKey = [](const CookContext& c) { return filesKey(c, {"path"}); }, .usesTime = [](const ParamMap&) { return true; }});
}

}  // namespace ff::nodes
