#include "ff/picture.h"

#include "exr.h"
#include "ff/files.h"
#include "ff/mesh_io.h"

#include <stb_image.h>
#include <stb_image_write.h>

#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>

namespace ff {
namespace {

float fromDisplay(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float display(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }
uint8_t byte(float v) { return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); }

void append(void* target, void* data, int size) { static_cast<std::string*>(target)->append(static_cast<char*>(data), size_t(size)); }

}  // namespace

Picture::Picture(int w, int h) : width(w), height(h) {
    if (w < 1 || h < 1 || w > kMaxSide || h > kMaxSide || size_t(w) * size_t(h) > (size_t(1) << 26))
        throw std::runtime_error("El tamaño de la imagen no es válido");
    color.assign(size_t(w) * size_t(h), Vec4::Zero());
}

Picture::Picture(const Image& image) : Picture(image.width, image.height) {
    std::array<float, 256> light;
    for (size_t i = 0; i < 256; ++i) light[i] = fromDisplay(float(i) / 255);
    for (size_t i = 0; i < color.size(); ++i) {
        const uint8_t* p = &image.rgba[4 * i];
        const float a = float(p[3]) / 255;
        color[i] = Vec4(light[p[0]] * a, light[p[1]] * a, light[p[2]] * a, a);
    }
}

Image Picture::image() const {
    Image out{width, height, std::vector<uint8_t>(color.size() * 4)};
    tbb::parallel_for(0, height, [&](int y) {
        for (int x = 0; x < width; ++x) {
            const Vec4& c = at(x, y);
            uint8_t* p = &out.rgba[4 * index(x, y)];
            const float a = std::clamp(c.w(), 0.f, 1.f);
            for (int k = 0; k < 3; ++k) p[k] = a > 0 ? byte(display(std::max(c[k], 0.f) / a)) : uint8_t(0);
            p[3] = byte(a);
        }
    });
    return out;
}

Picture loadPicture(const std::filesystem::path& path) {
    const std::string bytes = readFile(path);
    if (bytes.starts_with("\x76\x2f\x31\x01")) return decodeExr(bytes, toUtf8(path));
    const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
    if (bytes.size() > size_t(std::numeric_limits<int>::max()) || !stbi_is_hdr_from_memory(data, int(bytes.size())))
        return Picture(decodeImage(bytes, toUtf8(path)));
    int width = 0, height = 0, channels = 0;
    const std::unique_ptr<float, void (*)(void*)> pixels(
        stbi_loadf_from_memory(data, int(bytes.size()), &width, &height, &channels, 3), stbi_image_free);
    if (!pixels) throw std::runtime_error("«" + toUtf8(path) + "» no es una imagen que se pueda leer");
    Picture out(width, height);
    for (size_t i = 0; i < out.color.size(); ++i) {
        const float* p = pixels.get() + 3 * i;
        out.color[i] = Vec4(p[0], p[1], p[2], 1);
        if (!out.color[i].allFinite()) out.color[i] = Vec4(0, 0, 0, 1);
    }
    return out;
}

void savePicture(const Picture& p, const std::filesystem::path& path) {
    std::string kind = toUtf8(path.extension()), encoded;
    std::transform(kind.begin(), kind.end(), kind.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (p.color.empty()) throw std::runtime_error("La imagen está vacía");
    if (kind == ".png") encoded = encodePng(p.image());
    else if (kind == ".jpg" || kind == ".jpeg") {
        Picture opaque = p;
        for (Vec4& c : opaque.color) c.w() = 1;
        const Image im = opaque.image();
        if (!stbi_write_jpg_to_func(append, &encoded, im.width, im.height, 4, im.rgba.data(), 92)) encoded.clear();
    } else if (kind == ".hdr") {
        std::vector<float> rgb;
        rgb.reserve(p.color.size() * 3);
        for (const Vec4& c : p.color)
            for (int k = 0; k < 3; ++k) rgb.push_back(std::max(c[k], 0.f));
        if (!stbi_write_hdr_to_func(append, &encoded, p.width, p.height, 3, rgb.data())) encoded.clear();
    } else if (kind == ".exr") encoded = encodeExr(p);
    else throw std::runtime_error("Las imágenes se guardan en PNG, JPG, HDR o EXR: elige una de esas extensiones");
    if (encoded.empty()) throw std::runtime_error("No se ha podido codificar la imagen");
    writeFileSafely(path, encoded);
}

void saveResult(const Geometry& result, const std::filesystem::path& path) {
    if (result.picture) savePicture(*result.picture, path);
    else saveMesh(result, path);
}

}  // namespace ff
