// Entender textos escritos por personas: sin distinguir tildes ni mayúsculas.
#pragma once

#include "ff/math.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ff::words {

/// En minúsculas y sin tildes. La ñ se queda en n. Lo que no es una letra latina no cambia.
std::string plain(std::string_view text);
std::string trimmed(std::string_view text);
std::vector<std::string> split(std::string_view text);
std::vector<std::string> lines(std::string_view text);

/// Cierto si aparece esa palabra entera. `word` ya va en minúsculas y sin tildes; si acaba en «*», vale el principio.
bool has(const std::string& plainText, std::string_view word);
bool hasAny(const std::string& plainText, std::initializer_list<std::string_view> list);

/// Número con coma o con punto.
std::optional<double> number(std::string_view word);

/// Color por su nombre en español, o «#rrggbb». Vale en femenino y en plural.
std::optional<Vec3> color(std::string_view plainWord);

}  // namespace ff::words
