#pragma once

#include "ff/geometry.h"

#include <filesystem>

namespace ff {

struct ObjOptions {
    bool weld = true;  ///< Une los puntos que ocupan el mismo lugar.
    bool fit = false;  ///< Centra el objeto y lo escala a 2 unidades.
};

/// Lee la malla de un archivo OBJ. Lanza CookError con la ruta o la línea del problema.
Geometry loadObj(const std::filesystem::path& path, const ObjOptions& options = {});

/// Escribe un OBJ con un objeto por pieza y las caras interiores en su propio
/// material. Lanza CookError si no puede escribir.
void saveObj(const Geometry& geometry, const std::filesystem::path& path);

}  // namespace ff
