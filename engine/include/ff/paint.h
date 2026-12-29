#pragma once

#include "ff/bvh.h"
#include "ff/geometry.h"
#include "ff/mesh_ops.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ff {

/// Recorrido de un pincel sobre una superficie.
///
/// Los lugares son los de reposo (`attr::rest`), así que la pintura no se mueve
/// de sitio cuando un hueso o un ruido deforman la malla, ni depende de cuántos
/// puntos tenga. Escrito es una línea por recorrido.
struct Stroke {
    struct Dab {
        Vec3 place = Vec3::Zero(), normal = Vec3::UnitY();
        bool operator==(const Dab&) const = default;
    };
    float radius = 0.1f;
    float strength = 1;            ///< De 0 a 1.
    float hardness = 0.5f;         ///< Parte del radio que se pinta por igual.
    Vec3 color = Vec3::Ones();
    bool erase = false;
    int mirror = -1;               ///< Eje en el que se repite al otro lado, o -1.
    std::vector<Dab> dabs;
    bool operator==(const Stroke&) const = default;

    /// Cuánto pinta en cada punto, de 0 a 1. Lo que mira hacia el otro lado no se
    /// toca, para que el pincel no atraviese las paredes finas.
    std::vector<float> weights(const std::vector<Vec3>& places, const std::vector<Vec3>& normals) const;
};

/// Lanza CookError si el texto no se entiende.
std::vector<Stroke> parseStrokes(std::string_view text);
std::string strokeText(const Stroke& stroke);

/// Encuentra el lugar de una malla al que se apunta.
class SurfacePicker {
public:
    explicit SurfacePicker(const Geometry& geometry);
    struct Hit {
        Stroke::Dab dab;  ///< En reposo.
        Vec3 place;       ///< Donde se ve ahora.
    };
    std::optional<Hit> pick(const Ray& ray) const;

private:
    std::vector<Vec3> places_, rest_;
    std::vector<Triangle> tris_;
    Bvh tree_;
};

/// Nombre del atributo con lo que se ha pintado para un hueso; el primero es el 1.
std::string boneAttribute(int bone);
inline constexpr std::string_view kMask = "mask";

/// Copia con el atributo de colores: azul en 0 y rojo en 1. Sirve para verlo mientras se pinta.
Geometry withMaskColors(const Geometry& geometry, std::string_view attribute);

}  // namespace ff
