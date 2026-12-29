#pragma once

#include "ff/sound.h"

#include <optional>

/// Efectos de sonido y música hechos desde cero con síntesis: nada está grabado, así
/// que son de quien los crea.
namespace ff::foley {

struct Effect {
    std::string kind = "impacto";
    std::string material = "madera";  ///< Para pasos, golpes y puertas.
    double seconds = 0;    ///< 0: lo que dure ese efecto.
    double intensity = 0.6, size = 0.5;  ///< De 0 a 1. Lo grande suena más grave.
    double distance = 0;   ///< De 0 (al lado) a 1 (muy lejos).
    double room = 0.2;     ///< Reverberación, de 0 a 1.
    int seed = 1;          ///< Con cada número sale una variación distinta.
};

struct Kind {
    std::string_view id, label, names;  ///< `names`: palabras con las que se pide.
    double seconds;
    bool ambient;  ///< Se puede repetir sin que se note el corte.
};
const std::vector<Kind>& kinds();
const std::vector<std::pair<std::string, std::string>>& materials();

/// Estéreo a 48 000 Hz. Lanza std::runtime_error si no conoce esa clase.
Sound make(const Effect& effect, std::stop_token stop = {});

/// «explosión enorme lejos», «pasos en madera», «música triste». Nada si no se entiende.
std::optional<Effect> describe(std::string_view text);

/// WAV de 24 bits. Lanza std::runtime_error.
void saveWav24(const Sound& sound, const std::filesystem::path& path);

}  // namespace ff::foley
