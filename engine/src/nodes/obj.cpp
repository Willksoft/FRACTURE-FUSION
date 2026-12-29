#include "ff/mesh_io.h"
#include "ff/files.h"
#include "hash.h"
#include "nodes/nodes.h"

#include <map>
#include <mutex>

namespace ff::nodes {
namespace {

void addStamp(Hasher& h, const std::filesystem::path& path) {
    std::error_code error;
    const auto time = std::filesystem::last_write_time(path, error);
    if (!error) h.add(uint64_t(time.time_since_epoch().count()));
    const auto size = std::filesystem::file_size(path, error);
    if (!error) h.add(uint64_t(size));
}

/// Archivos que acompañan a cada malla. Solo se conocen al leerla, así que se
/// recuerdan: si uno cambia, la malla se vuelve a leer.
class Companions {
public:
    static Companions& shared() {
        static Companions all;
        return all;
    }
    void remember(const std::string& mesh, std::vector<std::filesystem::path> files) {
        const std::lock_guard lock(mutex_);
        Known& k = known_[mesh];
        k.stamp = stampOf(files);
        k.files = std::move(files);
    }
    /// Cuántas veces ha cambiado alguno.
    uint64_t changes(const std::string& mesh) {
        const std::lock_guard lock(mutex_);
        const auto it = known_.find(mesh);
        if (it == known_.end()) return 0;
        Known& k = it->second;
        if (const uint64_t now = stampOf(k.files); now != k.stamp) k.stamp = now, ++k.changes;
        return k.changes;
    }

private:
    struct Known {
        std::vector<std::filesystem::path> files;
        uint64_t stamp = 0, changes = 0;
    };
    static uint64_t stampOf(const std::vector<std::filesystem::path>& files) {
        Hasher h;
        for (const auto& f : files) addStamp(h, f), h.add(uint64_t(1));
        return h.value();
    }
    std::mutex mutex_;
    std::map<std::string, Known> known_;
};

Geometry importMesh(CookContext& c) {
    const auto path = c.getPath("path");
    if (path.empty()) throw CookError("Elige un archivo");
    std::vector<std::string> warnings;
    std::vector<std::filesystem::path> files;
    Geometry g = loadMesh(path, {.weld = c.getBool("weld"), .fit = c.getBool("fit"), .zUp = c.getString("up") == "z", .warnings = &warnings, .files = &files});
    rememberFiles(path, std::move(files));
    for (auto& w : warnings) c.warn(std::move(w));
    return g;
}

}  // namespace

uint64_t filesKey(const CookContext& c, std::initializer_list<std::string_view> params) {
    Hasher h;
    for (const auto name : params) {
        if (c.getString(name).empty()) continue;
        const auto path = c.getPath(name);
        addStamp(h, path);
        h.add(toUtf8(path));
    }
    return h.value();
}

void rememberFiles(const std::filesystem::path& mesh, std::vector<std::filesystem::path> files) {
    Companions::shared().remember(toUtf8(mesh), std::move(files));
}

uint64_t meshKey(const CookContext& c) {
    Hasher h;
    h.add(filesKey(c, {"path"}));
    if (!c.getString("path").empty()) h.add(Companions::shared().changes(toUtf8(c.getPath("path"))));
    return h.value();
}

uint64_t stampOf(const std::filesystem::path& path) {
    Hasher h;
    addStamp(h, path);
    return h.value();
}

void registerObj(Registry& registry) {
    registry.add({.id = "import_obj", .label = "Importar malla", .category = category::files,
                  .description = "Lee un archivo OBJ, STL, PLY, GLB, GLTF, FBX o USD, con sus materiales y texturas.", .inputs = {},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileOpen),
                             ParamSpec::boolean("weld", "Soldar puntos repetidos", true)
                                 .tip("Muchos programas exportan las caras sueltas. Al soldarlas, la malla se cierra."),
                             ParamSpec::boolean("fit", "Centrar y ajustar tamaño", true),
                             ParamSpec::choice("up", "En el archivo, arriba es", {{"y", "Y"}, {"z", "Z"}})
                                 .tip("Muchos STL y PLY tienen el eje Z hacia arriba: si el objeto sale tumbado, elige Z.")},
                  .cook = importMesh, .externalKey = meshKey});
    registry.add({.id = "export_obj", .label = "Exportar malla", .category = category::files,
                  .description = "Guarda la geometría en OBJ, STL, PLY, GLB, USDA o ABC, y el humo en VDB, según la extensión del archivo.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::file("path", "Archivo", ParamType::FileSave)},
                  .cook = [](CookContext& c) { return c.input(0); }, .externalKey = {}, .exportsFile = true});
}

}  // namespace ff::nodes
