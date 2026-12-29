#include "ff/files.h"
#include "formats/formats.h"
#include "hash.h"
#include "nodes/nodes.h"

namespace ff::nodes {
namespace {

std::filesystem::path chosenFile(const CookContext& c) {
    const auto path = c.getPath("path");
    if (path.empty()) return path;
    return c.getBool("sequence") ? sequenceFile(path, c.frame() - 1 + c.getInt("shift")) : path;
}

Geometry load(CookContext& c) {
    const auto path = chosenFile(c);
    if (path.empty()) throw CookError("Elige un archivo");
    formats::VdbOptions o;
    o.density = c.getString("density");
    o.heat = c.getString("heat");
    for (std::string* s : {&o.density, &o.heat}) {
        const size_t first = s->find_first_not_of(" \t\r\n"), last = s->find_last_not_of(" \t\r\n");
        *s = first == std::string::npos ? "" : s->substr(first, last - first + 1);
    }
    o.thickness = c.getFloat("thickness");
    o.opacity = c.getFloat("opacity");
    o.scale = c.getFloat("scale");
    o.color = c.getVec3("color");
    o.zUp = c.getBool("z_up");
    try {
        return formats::readVdb(readFile(path), o, [&](std::string text) { c.warn(std::move(text)); });
    } catch (const CookError&) {
        throw;
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
}

}  // namespace

void registerVolumes(Registry& registry) {
    ParamSpec path = ParamSpec::file("path", "Archivo", ParamType::FileOpen);
    path.volume = true;
    registry.add({.id = "import_volume", .label = "Importar humo", .category = category::files,
                  .description = "Lee humo y fuego de un archivo VDB hecho con este u otro programa, uno solo o una secuencia numerada.",
                  .inputs = {},
                  .params = {std::move(path),
                             ParamSpec::boolean("sequence", "Es una secuencia", false).tip("Lee en cada fotograma el archivo con su número: «humo_0001.vdb», «humo_0002.vdb»…"),
                             ParamSpec::integer("shift", "Empieza en el número", 1, 0, 200).limits(0, 1000000),
                             ParamSpec::real("thickness", "Densidad", 1, 0, 5).limits(0, 1e6),
                             ParamSpec::real("opacity", "Opacidad", 8, 0, 50).limits(0, 1e5),
                             ParamSpec::vector("color", "Color del humo", Vec3(0.75f, 0.75f, 0.75f), 0, 1).limits(0, 1),
                             ParamSpec::real("scale", "Tamaño", 1, 0.01, 10).limits(1e-6, 1e6).tip("0.01 si el archivo está en centímetros."),
                             ParamSpec::boolean("z_up", "Viene con Z hacia arriba", false).tip("Como los de Blender."),
                             ParamSpec::text("density", "Rejilla del humo", "").tip("Vacío: la que se llame «density»."),
                             ParamSpec::text("heat", "Rejilla del fuego", "").tip("Vacío: la que se llame «flame» o «temperature».")},
                  .cook = load,
                  .externalKey = [](const CookContext& c) {
                      Hasher h;
                      h.add(filesKey(c, {"path"}));
                      h.add(c.getBool("sequence") && !c.getString("path").empty() ? sequenceStamp(c.getPath("path")) : 0);
                      return h.value();
                  },
                  .usesTime = [](const ParamMap& p) { return std::get<bool>(p.at("sequence")); }});
}

}  // namespace ff::nodes
