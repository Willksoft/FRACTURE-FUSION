#pragma once

#include <string>
#include <string_view>

namespace ff::voice {

/// Saca de un .tgz o un .zip el archivo cuyo nombre termina así. Lanza std::runtime_error.
std::string unpackOne(const std::string& archive, std::string_view ending);

}  // namespace ff::voice
