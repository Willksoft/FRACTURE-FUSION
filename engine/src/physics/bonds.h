#pragma once

#include "ff/geometry.h"

namespace ff {

/// Superficie común entre dos piezas que salieron del mismo corte.
struct Bond {
    int32_t a = 0, b = 0;  ///< a < b
    double area = 0;
};

/// Busca qué piezas están pegadas: las que tienen caras de corte enfrentadas y
/// en contacto. El resultado está ordenado por (a, b).
std::vector<Bond> findBonds(const Geometry& geometry, const std::vector<int32_t>& pieceOfPoint, int32_t pieces);

}  // namespace ff
