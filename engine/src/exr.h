#pragma once

#include "ff/picture.h"

#include <string>
#include <string_view>

namespace ff {

/// Lee un EXR: color, distancia (canal Z) y normales. `name` sale en los errores.
/// Lanza std::runtime_error.
Picture decodeExr(std::string_view bytes, const std::string& name);
std::string encodeExr(const Picture& picture);

}  // namespace ff
