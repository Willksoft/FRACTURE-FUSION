#pragma once

#include "ff/graph.h"

namespace ff {

/// Valores de un nodo en un fotograma: los que tienen claves, ya interpolados.
ParamMap paramsAt(const Node& node, int frame);

/// Valor que marcan unas claves en un fotograma. Entre dos claves arranca y
/// frena con suavidad; antes de la primera y después de la última no cambia.
ParamValue valueAt(const std::vector<Keyframe>& keys, int frame);

}  // namespace ff
