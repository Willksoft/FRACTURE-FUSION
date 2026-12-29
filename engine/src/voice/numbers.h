#pragma once

#include <cstdint>
#include <string>

namespace ff::voice {

enum class One { Alone, Masculine, Feminine };  ///< «uno», «un libro» o «una casa».

/// Un número entero con palabras.
std::u32string cardinal(int64_t value, One one = One::Alone);
/// «primero», «segunda»… hasta 99; más allá, vacío.
std::u32string ordinal(int value, bool feminine);
/// Valor de un número romano bien escrito, o 0.
int roman(std::u32string_view text);

}  // namespace ff::voice
