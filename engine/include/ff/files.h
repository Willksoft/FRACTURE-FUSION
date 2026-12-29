#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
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

/// Lo mismo por partes, para lo que no conviene tener entero en memoria. Sin
/// commit() no queda nada escrito.
class FileWriter {
public:
    explicit FileWriter(std::filesystem::path path);
    ~FileWriter();
    FileWriter(const FileWriter&) = delete;
    FileWriter& operator=(const FileWriter&) = delete;

    void write(std::string_view content);
    /// Cambia algo ya escrito.
    void patch(uint64_t offset, std::string_view content);
    uint64_t size() const { return size_; }
    /// Archivo temporal, con todo lo escrito hasta ahora.
    const std::filesystem::path& flushed();
    void commit();

private:
    void check();
    std::filesystem::path path_, temporary_;
    std::ofstream file_;
    uint64_t size_ = 0;
};

/// Archivo de un fotograma de una secuencia: «humo.png» da «humo_0012.png». Si
/// el nombre tiene almohadillas, el número va en su lugar: «f####.png».
std::filesystem::path numberedFile(const std::filesystem::path& path, int frame);

/// Para meter datos binarios en un texto JSON.
std::string base64(std::string_view data);

}  // namespace ff
