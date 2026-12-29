#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace ff {

class Geometry;
struct Image;
struct Sound;

/// Guarda una animación fotograma a fotograma. En USDA, ABC, AVI y MP4 va toda en un
/// archivo; en los demás formatos, cada fotograma en el suyo, con su número.
class SequenceWriter {
public:
    /// Con un solo fotograma, el archivo no lleva número.
    SequenceWriter(std::filesystem::path path, int first, int last, int fps);
    /// Sin finish(), los archivos únicos no se guardan.
    ~SequenceWriter();

    /// Lo que se oye, desde el primer fotograma. Va antes que las imágenes. Solo lo
    /// guardan AVI y MP4; en los demás formatos no hace nada.
    void sound(Sound sound);

    /// Lo que entrega un nodo: su imagen, si la tiene, o su geometría. Los
    /// fotogramas van en orden. Lanza std::runtime_error.
    void add(const Geometry& result, int frame);
    /// Una imagen ya calculada, en PNG, JPG, AVI o MP4.
    void add(const Image& image, int frame);
    void finish();

    /// Cierto si todos los fotogramas van en el mismo archivo.
    bool oneFile() const;
    /// Archivo en el que va un fotograma.
    std::filesystem::path file(int frame) const;

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

/// Guarda un solo resultado.
void saveResult(const Geometry& result, const std::filesystem::path& path);

/// Extensión en minúsculas y sin punto.
std::string extensionOf(const std::filesystem::path& path);

}  // namespace ff
