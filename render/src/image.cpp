#include "ff/render/image.h"

#include "ff/files.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

#include <stdexcept>
#include <string>

namespace ff {

void savePng(const Image& image, const std::filesystem::path& path) {
    std::string encoded;
    const int ok = stbi_write_png_to_func(
        [](void* target, void* data, int size) { static_cast<std::string*>(target)->append(static_cast<char*>(data), size_t(size)); },
        &encoded, image.width, image.height, 4, image.rgba.data(), image.width * 4);
    if (!ok) throw std::runtime_error("No se ha podido codificar la imagen");
    writeFileSafely(path, encoded);
}

}  // namespace ff
