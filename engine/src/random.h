#pragma once

#include "hash.h"

namespace ff {

/// Números pseudoaleatorios repetibles en cualquier sistema y compilador.
///
/// Cada par (semilla, elemento) tiene su propia secuencia, de modo que el
/// resultado no depende del orden ni del número de hilos.
class Random {
public:
    explicit Random(uint64_t seed, uint64_t element = 0)
        : state_(mix64(mix64(seed + 0x9e3779b97f4a7c15ull) ^ (element * 0xd1342543de82ef95ull))) {}

    uint64_t bits() { return mix64(state_ += 0x9e3779b97f4a7c15ull); }
    /// Valor uniforme en [0, 1).
    double unit() { return double(bits() >> 11) * 0x1.0p-53; }

private:
    uint64_t state_;
};

}  // namespace ff
