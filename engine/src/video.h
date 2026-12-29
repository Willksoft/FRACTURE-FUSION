// Vídeo AVI con una imagen JPG por fotograma (Motion JPEG): se abre en casi
// cualquier programa y se puede leer desde cualquier fotograma.
#pragma once

#include "ff/files.h"
#include "ff/image.h"
#include "ff/sound.h"

#include <vector>

namespace ff {

class VideoWriter {
public:
    /// `sound` empieza con el primer fotograma. Se guarda sin comprimir, repartido entre las imágenes.
    VideoWriter(const std::filesystem::path& path, int width, int height, int fps, Sound sound = {});
    void add(const Image& image);
    void finish();

private:
    std::string header() const;
    uint32_t headerSize() const { return sound_.samples.empty() ? 224 : 324; }
    void chunk(const char* id, const std::string& bytes);
    FileWriter file_;
    int width_, height_, fps_;
    Sound sound_;
    size_t heard_ = 0;  ///< Instantes de sonido ya escritos.
    struct Entry {
        const char* id;
        uint32_t offset, size;
    };
    std::vector<Entry> chunks_;
    uint32_t frames_ = 0;
    uint32_t largest_ = 0;
};

struct VideoFrame {
    Image image;
    int count = 0;   ///< Fotogramas que tiene el vídeo.
    double fps = 0;  ///< Por segundo; 0 si el archivo no lo dice.
};
/// Fotograma de un vídeo, desde 0; si no hay tantos, el último. Lanza std::runtime_error.
VideoFrame readVideoFrame(const std::filesystem::path& path, int index);

}  // namespace ff
