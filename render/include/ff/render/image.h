#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace ff {

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;

    const uint8_t* pixel(int x, int y) const { return &rgba[size_t(4 * (y * width + x))]; }
};

/// Lanza std::runtime_error si no se puede escribir.
void savePng(const Image& image, const std::filesystem::path& path);

}  // namespace ff
