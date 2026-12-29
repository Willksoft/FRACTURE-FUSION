// Resumen MD5 (RFC 1321). Solo para comprobar que una descarga ha llegado entera:
// es lo que publica Poly Haven.
#pragma once

#include <string>
#include <string_view>

namespace ff {

/// Treinta y dos cifras hexadecimales en minúscula.
std::string md5(std::string_view bytes);

}  // namespace ff
