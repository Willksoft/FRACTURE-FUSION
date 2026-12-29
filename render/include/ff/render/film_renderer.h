#pragma once

#include "ff/geometry.h"
#include "ff/image.h"
#include "ff/render/camera.h"

#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace ff {

/// Cuánto se esmera el render de una película.
enum class FilmQuality {
    Draft,   ///< Para ver el movimiento y la luz deprisa.
    Normal,  ///< Para la mayoría de las películas.
    Cinema,  ///< Más limpio en sombras, reflejos y desenfoques; varias veces más lento.
};

/// «borrador», «normal» o «cine». Vacío si no es ninguno.
std::optional<FilmQuality> filmQualityNamed(std::string_view name);
const char* filmQualityName(FilmQuality quality);

struct FilmOptions {
    int width = 1280, height = 720;
    FilmQuality quality = FilmQuality::Normal;
    double fps = 24;
    float shutter = 0.5f;   ///< Parte del fotograma que está abierto el obturador: deja la estela del movimiento. 0.5 es lo normal en cine.
    float glow = 0.05f;     ///< Resplandor alrededor de lo que brilla mucho.
    float vignette = 0.18f; ///< Cuánto se oscurecen las esquinas.
};

/// Render de una película, fotograma a fotograma y siempre en el procesador.
///
/// Cada fotograma aprovecha la luz ya calculada en los anteriores: la lleva a su
/// nuevo sitio siguiendo el movimiento de la cámara y de los objetos. Por eso es
/// mucho más rápido que un render suelto, y no parpadea. El resultado no depende
/// del número de hilos, pero sí de los fotogramas anteriores: para empezar por la
/// mitad de un plano, conviene pasar antes los `warmup()` anteriores.
class FilmRenderer {
public:
    /// Lanza std::invalid_argument si el tamaño no es válido.
    explicit FilmRenderer(const FilmOptions& options);
    ~FilmRenderer();

    /// Dibuja el siguiente fotograma. Usa la cámara de la escena si la tiene y, si no,
    /// `view`. Los objetos se siguen por sus puntos si sus caras no cambian de un
    /// fotograma a otro; si cambian, por la velocidad `v` de los puntos.
    /// Lanza std::runtime_error si se interrumpe; después hay que llamar a cut().
    Image frame(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, std::stop_token stop = {});

    /// El próximo fotograma es de otro plano: no se aprovecha nada. Si la cámara
    /// salta de golpe, se hace solo.
    void cut();

    /// Fotogramas anteriores que hacen falta para que uno quede como en la película entera.
    static int warmup(FilmQuality quality);

    /// Tiempos del último fotograma, en segundos.
    struct Stats {
        double prepare = 0, trace = 0, clean = 0, finish = 0;
        double samples = 0;  ///< Muestras nuevas por píxel, de media.
        double reused = 0;   ///< Parte de la imagen que aprovecha lo anterior.
    };
    const Stats& stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
