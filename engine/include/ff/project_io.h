#pragma once

#include "ff/graph.h"

namespace ff {

/// El proyecto no se puede leer o escribir. El mensaje es para el usuario.
struct ProjectError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct LoadedProject {
    Graph graph;
    std::vector<std::string> warnings;  ///< Detalles que no se han podido recuperar.
};

/// Guarda el grafo en un archivo .ffp (JSON). Las rutas de archivos que están
/// junto al proyecto se guardan relativas a él, para poder mover la carpeta.
void saveProject(const Graph& graph, const std::filesystem::path& path);

LoadedProject loadProject(const std::filesystem::path& path, const Registry& registry = Registry::builtin());

}  // namespace ff
