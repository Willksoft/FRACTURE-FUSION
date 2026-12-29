// Busca en una grabación los sonidos de un texto.
#pragma once

#include "ff/voice.h"

#include <array>
#include <string_view>
#include <vector>

namespace ff::voice {

inline constexpr int kFeatures = 26;
inline constexpr double kStep = 0.01;  ///< Segundos entre dos medidas.

/// Cómo suena cada centésima de segundo: timbre, fuerza y cómo cambian.
struct Hearing {
    std::vector<std::array<float, kFeatures>> frames;
    std::vector<float> loud;  ///< De 0 a 1.
};
/// `samples` de un canal.
Hearing listen(const std::vector<float>& samples, int rate);

/// Clase de sonido a la que pertenece una letra fonética, o -1. La 0 es el silencio.
int classOf(char32_t sound);
int classCount();

/// Reparte los sonidos en el tiempo.
std::vector<Speech::Phone> align(const Hearing& hearing, std::u32string_view phones, std::stop_token stop = {});

/// Boca en cada medida, sin saber qué se dice.
std::vector<Mouth> guessMouth(const Hearing& hearing);

}  // namespace ff::voice
