#pragma once

#include "ff/node_type.h"

namespace ff::expression {

/// Sobre qué se repite el código.
enum class Over { Points, Prims };

/// Ejecuta el código una vez por cada punto o cara de la primera entrada. Lanza
/// CookError, con la línea, si no se entiende.
///
/// Es un lenguaje propio: solo hace cuentas con la geometría, no alcanza los
/// archivos ni el equipo, y por eso no necesita permiso para ejecutarse.
Geometry run(CookContext& c, const std::string& code, Over over, const std::map<std::string, double>& constants = {});

/// Valor de una condición en cada punto o cara: cierto si no es cero.
std::vector<uint8_t> test(CookContext& c, const std::string& condition, Over over);

/// Cierto si el resultado cambia con el fotograma.
bool usesTime(const std::string& code);

}  // namespace ff::expression

namespace ff {

/// Quita puntos, con las caras que los usan.
Geometry withoutPoints(const Geometry& geometry, const std::vector<uint8_t>& removed);
/// Quita caras. Con `loosePoints`, también los puntos que se quedan sin ninguna.
Geometry withoutPrims(const Geometry& geometry, const std::vector<uint8_t>& removed, bool loosePoints);

}  // namespace ff
