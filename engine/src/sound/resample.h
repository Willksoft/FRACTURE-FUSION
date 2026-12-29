// Cambio de velocidad con un filtro sinc: sin el silbido de repetir o promediar muestras.
#pragma once

#include <cstddef>
#include <vector>

namespace ff {

class Resampler {
public:
    /// `ratio`: muestras de entrada que se recorren por cada una de salida.
    explicit Resampler(double ratio);
    /// Valor en una posición, que puede caer entre dos muestras o fuera del sonido (silencio).
    float at(const float* samples, size_t frames, size_t stride, double position) const;

private:
    int reach_;                ///< Muestras que mira a cada lado.
    std::vector<float> table_;  ///< Mitad del filtro, con `kSteps` valores por muestra de entrada.
};

/// Un solo canal recorrido `ratio` veces más deprisa: sube el tono y acorta.
std::vector<float> faster(const std::vector<float>& samples, double ratio);

}  // namespace ff
