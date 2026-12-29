#pragma once

#include <string>
#include <vector>

/// Órdenes «compara» y «ajusta». Lanza std::invalid_argument si están mal escritas.
int runLikeness(const std::vector<std::string>& args);
/// Cierto si es una de ellas.
bool isLikenessCommand(const std::string& command);

inline constexpr const char* kLikenessUsage =
    "  ffusion-cli compara PROYECTO IMAGEN --side LADO [--node N] [-o HOJA.png]\n"
    "                                                 Mide cuánto se parece el modelo a la imagen y dice qué corregir\n"
    "  ffusion-cli ajusta PROYECTO IMAGEN --side LADO [IMAGEN2 --side LADO2...] [--node N] [--seconds S] -o PROYECTO2\n"
    "                                                 Afina los números de un «Objeto por piezas» para que su silueta caiga en la de las imágenes\n"
    "                                                 LADO: frente, lado (el frente, a la izquierda), izquierda, atras o techo\n";
