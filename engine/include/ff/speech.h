#pragma once

#include "ff/geometry.h"

#include <array>

namespace ff {

/// Cómo está la boca en un momento, de 0 a 1. Los nombres son los de las formas
/// que se ven al hablar, no los de los sonidos: «p», «b» y «m» se ven igual.
struct Mouth {
    enum Shape { Open, Wide, Round, Pucker, Closed, TeethLip, Tongue, Count };
    std::array<float, Count> amount{};  ///< a · e,i · o · u · p,b,m · f,v · l,n,t,d
    float loud = 0;                     ///< Fuerza de la voz, para mover la cabeza y las cejas.
    bool talking = false;

    /// Viaja en `detail`, para unir «Voz» con «Persona».
    void store(Geometry& geometry) const;
    /// Boca en reposo si la geometría no trae ninguna.
    static Mouth of(const Geometry& geometry);
};

}  // namespace ff
