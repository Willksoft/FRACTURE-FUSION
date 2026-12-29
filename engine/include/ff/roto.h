#pragma once

#include "ff/geometry.h"

#include <string>
#include <string_view>
#include <vector>

namespace ff {

/// Contorno dibujado a mano sobre una imagen, quizá distinto en varios fotogramas.
///
/// Los puntos van en partes del ancho y del alto, desde el centro y con la Y
/// hacia arriba. Escrito es un punto por línea, «x y», y «@12» antes de los que
/// son del fotograma 12. Todos los fotogramas tienen los mismos puntos.
class Roto {
public:
    struct Key {
        int frame = 1;
        std::vector<Vec2> points;
        bool operator==(const Key&) const = default;
    };

    /// Lanza CookError si el texto no se entiende.
    static Roto parse(std::string_view text);
    std::string text() const;

    /// Contorno en un fotograma. Entre dos dibujados, avanza de uno a otro.
    std::vector<Vec2> at(int frame) const;
    /// Cambia el contorno: en ese fotograma si está animado, o el primero si no.
    void set(int frame, bool animated, std::vector<Vec2> points);
    /// Añade un punto en el lado más cercano, en todos los fotogramas. Devuelve su lugar.
    size_t insert(int frame, bool animated, const Vec2& point);
    /// Quita un punto de todos los fotogramas. Siempre quedan tres.
    bool remove(size_t index);

    const std::vector<Key>& keys() const { return keys_; }

private:
    std::vector<Key> keys_;  ///< Por orden de fotograma. Nunca vacío.
};

/// Línea cerrada que pasa por los puntos, recta o suave.
std::vector<Vec2> rotoOutline(const std::vector<Vec2>& points, bool smooth);

/// Parte de cada píxel que queda dentro del contorno, de 0 a 1.
std::vector<float> rotoFill(const std::vector<Vec2>& outline, int width, int height);

}  // namespace ff
