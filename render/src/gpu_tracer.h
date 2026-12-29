#pragma once

#include "tracer_scene.h"

#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace ff {

/// Calcula las muestras del render final con la tarjeta gráfica, mediante
/// `trace.comp`. Los números al azar son los mismos que en el procesador.
class GpuTracer {
public:
    /// Sube la escena, que no hace falta conservar. Lanza std::runtime_error, con el
    /// motivo, si no hay tarjeta que sirva o si la escena no cabe en ella. Con
    /// `software`, valen también los dispositivos que dibujan con el procesador.
    GpuTracer(const TracerScene& scene, bool software);
    ~GpuTracer();

    /// Rellena una muestra de cada píxel. Devuelve falso si se interrumpe.
    bool sample(const SampleKey& key, std::vector<PixelSample>& out, const std::stop_token& stop);
    std::string deviceName() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
