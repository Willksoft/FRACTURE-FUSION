#pragma once

#include "ff/math.h"

#include <vector>

namespace ff {

/// De cantidad de luz (0,18 es un gris medio) a la imagen, de 0 a 1 y también lineal.
/// Como en una película: los negros caen despacio, las luces fuertes se comprimen en
/// vez de quemarse y, al hacerlo, pierden color.
Vec3 filmTone(const Vec3& light);

/// De luz a los números de una imagen, con la curva sRGB que esperan las pantallas y los vídeos.
Vec3 onScreen(const Vec3& light);

/// Resplandor alrededor de lo que brilla mucho, como en una lente de verdad. `amount` de 0 a 1.
void glow(std::vector<Vec3>& light, int width, int height, float amount);
/// Parte de la luz que llega a un punto de la imagen: algo menos en las esquinas.
float cornerFall(int x, int y, int width, int height, float amount);

}  // namespace ff
