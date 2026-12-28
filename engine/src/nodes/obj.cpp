#include "ff/mesh_io.h"
#include "ff/files.h"
#include "hash.h"
#include "nodes/nodes.h"

namespace ff::nodes {
namespace {

Geometry importMesh(CookContext& c) {
    const auto path = c.getPath("path");
    if (path.empty()) throw CookError("Elige un archivo");
    std::vector<std::string> warnings;
    Geometry g = loadMesh(path, {.weld = c.getBool("weld"), .fit = c.getBool("fit"), .zUp = c.getString("up") == "z", .warnings = &warnings});
    for (auto& w : warnings) c.warn(std::move(w));
    return g;
}

}  // namespace

uint64_t filesKey(const CookContext& c, std::initializer_list<std::string_view> params) {
    Hasher h;
    for (const auto name : params) {
        if (c.getString(name).empty()) continue;
        const auto path = c.getPath(name);
        std::error_code error;
        const auto time = std::filesystem::last_write_time(path, error);
        if (!error) h.add(uint64_t(time.time_since_epoch().count()));
        const auto size = std::filesystem::file_size(path, error);
        if (!error) h.add(uint64_t(size));
        h.add(toUtf8(path));
    }
    return h.value();
}

void registerObj(Registry& registry) {
    registry.add({.id = "import_obj", .label = "Importar malla", .category = category::files,
                  .description = "Lee un archivo OBJ, STL, PLY, GLB o GLTF, con sus materiales y texturas.", .inputs = {},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileOpen),
                             ParamSpec::boolean("weld", "Soldar puntos repetidos", true)
                                 .tip("Muchos programas exportan las caras sueltas. Al soldarlas, la malla se cierra."),
                             ParamSpec::boolean("fit", "Centrar y ajustar tamaño", true),
                             ParamSpec::choice("up", "En el archivo, arriba es", {{"y", "Y"}, {"z", "Z"}})
                                 .tip("Muchos STL y PLY tienen el eje Z hacia arriba: si el objeto sale tumbado, elige Z.")},
                  .cook = importMesh, .externalKey = [](const CookContext& c) { return filesKey(c, {"path"}); }});
    registry.add({.id = "export_obj", .label = "Exportar malla", .category = category::files,
                  .description = "Guarda la geometría en OBJ, STL, PLY o GLB, según la extensión del archivo.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileSave)},
                  .cook = [](CookContext& c) { return c.input(0); }, .externalKey = {}, .exportsFile = true});
}

}  // namespace ff::nodes
