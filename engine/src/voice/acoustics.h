// Cómo suena cada sonido del español, medido en frases dichas por las voces del programa.
// La tabla la escribe tools/medir_sonidos.cpp.
#pragma once

#include "voice/align.h"

namespace ff::voice {

struct Acoustics {
    float mean[kFeatures], precision[kFeatures];
};
inline constexpr int kClasses = 27;
extern const Acoustics kAcoustics[kClasses][2];  ///< Primera y segunda mitad.
extern const float kStay[kClasses];              ///< Logaritmo de la probabilidad de que siga una centésima más.
extern const float kShare[kClasses];             ///< Parte del tiempo que ocupa cada uno al hablar.
extern const char32_t kLetters[kClasses];

}  // namespace ff::voice
