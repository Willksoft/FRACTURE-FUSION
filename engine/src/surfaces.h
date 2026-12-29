// Superficies generadas por el programa: madera, tela, yeso, baldosa... Se usan
// en los decorados cuando no hay fotografías descargadas.
#pragma once

#include "ff/look.h"

#include <string_view>

namespace ff::surfaces {

enum class Kind { Planks, Wood, Fabric, Leather, Plaster, Tiles, Concrete, Carpet, Metal, Paint };

/// Material con sus imágenes. La imagen cubre `metersOf(kind)` metros.
Material make(Kind kind, const Vec3& color);
float metersOf(Kind kind);

}  // namespace ff::surfaces
