#pragma once

#include <filesystem>
#include <istream>
#include <ostream>

/// Servidor MCP por la entrada y la salida del programa: deja que un ayudante de IA
/// (Claude, un editor...) cree, cambie y vea películas. Solo toca archivos que estén
/// dentro de `folder`. Vuelve cuando se cierra la entrada.
int serveMcp(const std::filesystem::path& folder, std::istream& in, std::ostream& out);
