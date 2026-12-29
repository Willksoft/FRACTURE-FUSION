#include "ff/image.h"

#include "exr.h"

#include "ff/files.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 32768
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <limits>
#include <memory>
#include <stdexcept>

namespace ff {

Image decodeImage(std::string_view bytes, const std::string& name) {
    if (bytes.starts_with("\x76\x2f\x31\x01")) return decodeExr(bytes, name).image();
    const std::string problem = "«" + name + "» no es una imagen que se pueda leer";
    if (bytes.empty() || bytes.size() > size_t(std::numeric_limits<int>::max())) throw std::runtime_error(problem);
    int width = 0, height = 0, channels = 0;
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), int(bytes.size()), &width, &height, &channels, 4),
        stbi_image_free);
    if (!pixels || width < 1 || height < 1) throw std::runtime_error(problem);
    return {width, height, {pixels.get(), pixels.get() + size_t(width) * size_t(height) * 4}};
}

Image loadImage(const std::filesystem::path& path) { return decodeImage(readFile(path), toUtf8(path)); }

std::string encodePng(const Image& image) {
    std::string encoded;
    const int ok = stbi_write_png_to_func(
        [](void* target, void* data, int size) { static_cast<std::string*>(target)->append(static_cast<char*>(data), size_t(size)); },
        &encoded, image.width, image.height, 4, image.rgba.data(), image.width * 4);
    if (!ok) throw std::runtime_error("No se ha podido codificar la imagen");
    return encoded;
}

std::string encodeJpg(const Image& image, int quality) {
    std::string encoded;
    const int ok = stbi_write_jpg_to_func(
        [](void* target, void* data, int size) { static_cast<std::string*>(target)->append(static_cast<char*>(data), size_t(size)); },
        &encoded, image.width, image.height, 4, image.rgba.data(), quality);
    if (!ok) throw std::runtime_error("No se ha podido codificar la imagen");
    return encoded;
}

void savePng(const Image& image, const std::filesystem::path& path) { writeFileSafely(path, encodePng(image)); }

}  // namespace ff
