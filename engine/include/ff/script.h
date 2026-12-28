#pragma once

#include "ff/graph.h"

namespace ff {

/// Versión de Python encontrada, o un texto vacío si no hay ninguna.
std::string pythonVersion();

/// Cierto si el proyecto trae código propio, que hay que permitir antes de ejecutarlo.
bool hasScripts(const Graph& graph);

/// Añade a los nodos incluidos los de cada archivo .py de una carpeta. Devuelve
/// los problemas encontrados. Se llama al arrancar, antes de abrir proyectos: a
/// diferencia del código de un proyecto, las extensiones las instala el usuario.
std::vector<std::string> loadExtensions(const std::filesystem::path& folder);

}  // namespace ff
