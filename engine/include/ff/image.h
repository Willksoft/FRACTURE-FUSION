#pragma once

#include "ff/math.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ff {

/// Imagen de 8 bits por canal, con la primera fila arriba.
struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;

    const uint8_t* pixel(int x, int y) const { return &rgba[size_t(4 * (y * width + x))]; }
};

/// Lee PNG, JPG, BMP, TGA, GIF, PSD o HDR. Lanza std::runtime_error.
Image loadImage(const std::filesystem::path& path);
/// Lo mismo con el archivo ya en memoria. `name` sale en el mensaje de error.
Image decodeImage(std::string_view bytes, const std::string& name);

std::string encodePng(const Image& image);
/// Sin transparencia. `quality` va de 1 a 100.
std::string encodeJpg(const Image& image, int quality);
/// Lanza std::runtime_error si no se puede escribir.
void savePng(const Image& image, const std::filesystem::path& path);

/// Del color que se ve en pantalla a cantidad de luz, y al revés.
inline Vec3 toLinear(const Vec3& c) { return c.cwiseMax(0.f).array().pow(2.2f); }
inline Vec3 toDisplay(const Vec3& c) { return c.cwiseMax(0.f).array().pow(1 / 2.2f); }

}  // namespace ff
