#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace ff {

/// Ruta como texto UTF-8, con barras normales en todos los sistemas.
std::string toUtf8(const std::filesystem::path& path);
std::filesystem::path fromUtf8(std::string_view text);

/// Lee un archivo entero. Lanza std::runtime_error con un mensaje para el usuario.
std::string readFile(const std::filesystem::path& path);

/// Escribe en un archivo temporal y lo renombra al final: si algo falla, el
/// contenido anterior queda intacto. Lanza std::runtime_error.
void writeFileSafely(const std::filesystem::path& path, std::string_view content);

/// Archivo de un fotograma de una secuencia: «humo.png» da «humo_0012.png». Si
/// el nombre tiene almohadillas, el número va en su lugar: «f####.png».
std::filesystem::path numberedFile(const std::filesystem::path& path, int frame);

}  // namespace ff
