#pragma once

#include "ff/speech.h"

namespace ff::voice {

/// Forma de la boca al decir un sonido, en el orden de Mouth::Shape.
const std::array<float, Mouth::Count>& shapeOf(char32_t sound);

}  // namespace ff::voice
