#pragma once

#include "ff/geometry.h"
#include "ff/render/camera.h"
#include "ff/picture.h"

#include <memory>
#include <stop_token>
#include <string>

namespace ff {

/// Dónde se calcula el render final. Si la tarjeta gráfica no puede con la
/// escena, se hace en el procesador; PathTracer::gpuProblem dice por qué.
enum class RenderDevice {
    Cpu,
    Gpu,   ///< Cualquier dispositivo de Vulkan, también los que dibujan por software.
    Auto,  ///< Solo si hay una tarjeta gráfica de verdad.
};

/// Render final: sigue el recorrido de la luz. Cada muestra añade precisión; la
/// imagen se puede ver en cualquier momento. El resultado no depende del número
/// de hilos, y el de la tarjeta gráfica solo se distingue en el grano.
class PathTracer {
public:
    /// Usa la cámara de la escena si la tiene y, si no, `view`. Lanza
    /// std::invalid_argument si el tamaño no es válido. Con `transparent`, el cielo
    /// ilumina pero no se ve.
    PathTracer(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, int width, int height,
               bool transparent = false, RenderDevice device = RenderDevice::Cpu);
    ~PathTracer();

    /// Añade una muestra a cada píxel. Devuelve falso, sin añadirla, si se interrumpe.
    bool addSample(std::stop_token stop = {});
    int samples() const;

    /// Cierto mientras se use la tarjeta gráfica. Puede dejar de serlo a mitad de un
    /// render si la tarjeta falla: lo acumulado se conserva.
    bool onGpu() const;
    const std::string& deviceName() const;
    /// Por qué se ha acabado en el procesador; vacío si no se ha pedido otra cosa.
    const std::string& gpuProblem() const;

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
