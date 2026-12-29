// Vídeo AVI con una imagen JPG por fotograma (Motion JPEG): se abre en casi
// cualquier programa y se puede leer desde cualquier fotograma.
#pragma once

#include "ff/files.h"
#include "ff/image.h"

#include <vector>

namespace ff {

class VideoWriter {
public:
    VideoWriter(const std::filesystem::path& path, int width, int height, int fps);
    void add(const Image& image);
    void finish();

private:
    std::string header() const;
    FileWriter file_;
    int width_, height_, fps_;
    struct Entry {
        uint32_t offset, size;
    };
    std::vector<Entry> frames_;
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
