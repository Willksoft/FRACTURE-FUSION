#pragma once

#include "ff/image.h"

#include <filesystem>
#include <vector>

namespace ff {

class Geometry;

/// Imagen que viaja entre nodos, con la primera fila arriba.
///
/// El color es cantidad de luz (1 es blanco) ya multiplicada por la opacidad,
/// que va en el cuarto valor: así, sumar y desenfocar no deja bordes oscuros.
struct Picture {
    static constexpr int kMaxSide = 16384;

    int width = 0, height = 0;
    std::vector<Vec4> color;
    std::vector<float> depth;  ///< Metros hasta la cámara; infinito si no hay nada. Puede faltar.
    std::vector<Vec3> normal;  ///< Hacia dónde mira la superficie. Puede faltar.

    Picture() = default;
    /// Transparente. Lanza std::runtime_error si el tamaño no es válido.
    Picture(int width, int height);
    explicit Picture(const Image& image);

    size_t index(int x, int y) const { return size_t(y) * size_t(width) + size_t(x); }
    Vec4& at(int x, int y) { return color[index(x, y)]; }
    const Vec4& at(int x, int y) const { return color[index(x, y)]; }
    size_t byteSize() const { return color.size() * sizeof(Vec4) + depth.size() * sizeof(float) + normal.size() * sizeof(Vec3); }

    /// Para verla o guardarla, con 8 bits por canal.
    Image image() const;
};

/// Lee cualquier formato de loadImage(). En HDR y EXR conserva la luz por encima del blanco,
/// y en EXR también la distancia y las normales, si las trae.
Picture loadPicture(const std::filesystem::path& path);
/// PNG, JPG (sin transparencia) HDR o EXR, según la extensión. Lanza std::runtime_error.
void savePicture(const Picture& picture, const std::filesystem::path& path);

/// Guarda lo que entrega un nodo: su imagen, si la tiene, o su malla.
void saveResult(const Geometry& result, const std::filesystem::path& path);

}  // namespace ff
