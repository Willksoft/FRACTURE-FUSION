#pragma once

#include "ff/geometry.h"

#include <filesystem>

namespace ff {

struct ImportOptions {
    bool weld = true;  ///< Une los puntos que ocupan el mismo lugar.
    bool fit = false;  ///< Centra el objeto y lo escala a 2 unidades.
    bool zUp = false;  ///< En el archivo, el eje Z apunta hacia arriba.
    std::vector<std::string>* warnings = nullptr;  ///< Aquí se anota lo que no se ha podido usar.
    std::vector<std::filesystem::path>* files = nullptr;  ///< Y aquí, los archivos leídos: también materiales e imágenes.
};

/// Extensiones que se pueden leer y escribir, sin punto.
inline constexpr std::string_view kImportFormats[] = {"obj", "stl", "ply", "glb", "gltf", "fbx"};
inline constexpr std::string_view kExportFormats[] = {"obj", "stl", "ply", "glb", "usda", "vdb"};

/// Lee una malla en el formato que diga la extensión. Lanza CookError.
Geometry loadMesh(const std::filesystem::path& path, const ImportOptions& options = {});

/// Escribe la geometría en el formato que diga la extensión. OBJ, GLB y USDA llevan
/// materiales y texturas; PLY, colores; STL, solo la forma; VDB, solo humo y fuego. Lanza CookError.
void saveMesh(const Geometry& geometry, const std::filesystem::path& path);

}  // namespace ff
