#pragma once

#include "ff/geometry.h"

#include <stop_token>

namespace ff {

struct FractureOptions {
    /// Si una celda corta el objeto en trozos que no se tocan, cada uno es una pieza.
    bool splitIslands = true;
};

/// Rompe una malla en las celdas de Voronoi de `sites`.
///
/// El resultado lleva `piece` en puntos y caras, e `inside` a 1 en las caras
/// nuevas. Las piezas no comparten puntos. Si la malla está cerrada, cada pieza
/// también lo está; si está abierta, los cortes no se tapan.
Geometry voronoiFracture(const Geometry& geometry, std::span<const Vec3> sites,
                         const FractureOptions& options = {}, std::stop_token stop = {});

}  // namespace ff
