// Separar un objeto de su fondo y medir su contorno.
#pragma once

#include "ff/likeness.h"

#include <algorithm>

namespace ff::image3d {

using likeness::Cut;

/// Números en una rejilla, con la primera fila arriba.
struct Plane {
    int width = 0, height = 0;
    std::vector<float> v;

    Plane() = default;
    Plane(int w, int h, float value = 0) : width(w), height(h), v(size_t(w) * size_t(h), value) {}
    size_t index(int x, int y) const { return size_t(y) * size_t(width) + size_t(x); }
    float& at(int x, int y) { return v[index(x, y)]; }
    float at(int x, int y) const { return v[index(x, y)]; }
    /// Entre los cuatro más cercanos; el centro del primero está en (0, 0). Fuera, el del borde.
    float sample(float x, float y) const {
        x = std::clamp(x, 0.f, float(width - 1)), y = std::clamp(y, 0.f, float(height - 1));
        const int i = std::min(int(x), std::max(width - 2, 0)), j = std::min(int(y), std::max(height - 2, 0));
        const int i1 = std::min(i + 1, width - 1), j1 = std::min(j + 1, height - 1);
        const float a = x - float(i), b = y - float(j);
        return (at(i, j) * (1 - a) + at(i1, j) * a) * (1 - b) + (at(i, j1) * (1 - a) + at(i1, j1) * a) * b;
    }
};

/// Distancia de cada punto al más cercano de los marcados, al cuadrado, y cuál es (-1 si no hay ninguno).
void nearestMarked(const std::vector<uint8_t>& marked, int width, int height, std::vector<float>& squared, std::vector<int32_t>* which = nullptr);
/// Distancia al contorno en puntos: positiva dentro. Suavizada para que no se noten los escalones.
Plane signedDistance(const std::vector<uint8_t>& inside, int width, int height, float smooth = 0.8f);
/// Media con los vecinos, tres pasadas: casi una campana de Gauss.
void soften(Plane& plane, float sigma);
/// Partes unidas: el número de cada punto (-1 fuera) y cuántos tiene cada una.
std::vector<int32_t> islands(const std::vector<uint8_t>& mask, int width, int height, std::vector<int32_t>& sizes);

/// El objeto de una imagen, recortado a su caja con un margen de dos puntos.
struct Cutout {
    static constexpr int kMargin = 2;
    int width = 0, height = 0;
    std::vector<uint8_t> inside;
    std::vector<Vec3> color;  ///< Como se ve en pantalla. Fuera y en el borde, el del punto de dentro más cercano.
    Plane distance;           ///< Al contorno, en puntos.

    float objectWidth() const { return float(width - 2 * kMargin); }
    float objectHeight() const { return float(height - 2 * kMargin); }
    /// Color en un lugar de la caja, de (0, 0) arriba a la izquierda a (1, 1).
    Vec3 sample(float u, float v) const;
    Cutout mirrored() const;
};

/// Lanza std::runtime_error si no se distingue ningún objeto. `what` nombra la imagen en los
/// mensajes, como «La foto de frente».
Cutout cutOut(const Picture& picture, Cut cut, const std::string& what, std::stop_token stop, const std::function<void(std::string)>& warn);

/// De color de pantalla a Lab.
Vec3 toLab(const Vec3& display);

}  // namespace ff::image3d
