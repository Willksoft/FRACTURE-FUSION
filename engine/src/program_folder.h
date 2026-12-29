#pragma once

#include <filesystem>
#include <string>

namespace ff {

/// Carpeta donde está el programa.
std::filesystem::path programFolder();

/// Carpeta `name` de las que van con el programa («ia», «personas»), si tiene
/// dentro ese archivo; vacía si no está. Se busca junto al programa, donde la
/// pone la instalación y, al compilar, en el proyecto. Con la variable de
/// entorno FF_IA o FF_PERSONAS se elige otra (no en Windows).
std::filesystem::path findDataFolder(const std::string& name, const std::string& file);

}  // namespace ff
