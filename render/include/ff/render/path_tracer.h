#pragma once

#include "ff/geometry.h"
#include "ff/render/camera.h"
#include "ff/picture.h"

#include <memory>
#include <stop_token>

namespace ff {

/// Render final: sigue el recorrido de la luz con el procesador, sin tarjeta
/// gráfica. Cada muestra añade precisión; la imagen se puede ver en cualquier
/// momento. El resultado no depende del número de hilos.
class PathTracer {
public:
    /// Usa la cámara de la escena si la tiene y, si no, `view`. Lanza
    /// std::invalid_argument si el tamaño no es válido. Con `transparent`, el cielo
    /// ilumina pero no se ve.
    PathTracer(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, int width, int height,
               bool transparent = false);
    ~PathTracer();

    /// Añade una muestra a cada píxel. Devuelve falso, sin añadirla, si se interrumpe.
    bool addSample(std::stop_token stop = {});
    int samples() const;

    /// Imagen con lo acumulado. Con `denoise`, se limpia el grano que queda; si se
    /// interrumpe, la imagen no sirve.
    Image image(bool denoise = true, std::stop_token stop = {}) const;

    /// La misma imagen para componerla: con opacidad, distancia y forma.
    Picture picture(bool denoise = true, std::stop_token stop = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
