#include "ff/obj_io.h"
#include "hash.h"
#include "nodes/nodes.h"

namespace ff::nodes {
namespace {

Geometry importObj(CookContext& c) {
    const auto path = c.getPath("path");
    if (path.empty()) throw CookError("Elige un archivo OBJ");
    return loadObj(path, {.weld = c.getBool("weld"), .fit = c.getBool("fit")});
}

/// Fecha y tamaño del archivo: si cambian, hay que volver a leerlo.
uint64_t fileKey(const CookContext& c) {
    const auto path = c.getPath("path");
    std::error_code error;
    Hasher h;
    const auto time = std::filesystem::last_write_time(path, error);
    if (!error) h.add(uint64_t(time.time_since_epoch().count()));
    const auto size = std::filesystem::file_size(path, error);
    if (!error) h.add(uint64_t(size));
    const std::u8string name = path.u8string();
    h.add(std::string(name.begin(), name.end()));
    return h.value();
}

}  // namespace

void registerObj(Registry& registry) {
    registry.add({.id = "import_obj", .label = "Importar OBJ", .category = category::files,
                  .description = "Lee una malla de un archivo OBJ.", .inputs = {},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileOpen),
                             ParamSpec::boolean("weld", "Soldar puntos repetidos", true)
                                 .tip("Muchos programas exportan las caras sueltas. Al soldarlas, la malla se cierra."),
                             ParamSpec::boolean("fit", "Centrar y ajustar tamaño", true)},
                  .cook = importObj, .externalKey = fileKey});
    registry.add({.id = "export_obj", .label = "Exportar OBJ", .category = category::files,
                  .description = "Guarda la geometría en un archivo OBJ, con un objeto por pieza.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileSave)},
                  .cook = [](CookContext& c) { return c.input(0); }, .externalKey = {}, .exportsFile = true});
}

}  // namespace ff::nodes
