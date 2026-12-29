#pragma once

#include <optional>
#include <string>
#include <vector>

/// Órdenes del estudio: guion, crea y sonido. Nada si es otra orden.
std::optional<int> studioCommand(const std::vector<std::string>& args);
