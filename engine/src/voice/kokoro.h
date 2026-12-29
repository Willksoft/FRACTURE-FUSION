// La voz: el modelo Kokoro-82M (Apache-2.0) calculado con ONNX Runtime (MIT). Ninguno de
// los dos viene con el programa: se descargan cuando la persona lo pide.
#pragma once

#include "ff/library.h"

#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace ff::voice {

/// Una voz del catálogo: mezcla de las que trae el modelo. El timbre y la forma de
/// entonar se mezclan por separado.
struct Recipe {
    const char* id;
    const char* label;
    std::vector<std::pair<const char*, float>> timbre, melody;
    double pitch = 0;  ///< Semitonos: menos, un cuerpo más grande; más, más pequeño.
    double speed = 1;
};
const std::vector<Recipe>& recipes();
/// La primera si el nombre no está.
const Recipe& recipeOf(const std::string& id);

bool installed();
int64_t downloadBytes();
void install(const std::function<void(double)>& progress, std::stop_token stop);

/// Lo que cambia el resultado aunque el texto sea el mismo.
inline constexpr int kVersion = 1;
inline constexpr int kVoiceRate = 24000;
inline constexpr int kHop = 600;           ///< Muestras de cada unidad de duración.
inline constexpr size_t kMaxTokens = 510;  ///< Lo que admite el modelo de una vez.

/// Número de cada sonido para el modelo, o -1 si no lo conoce.
int tokenOf(char32_t sound);

class Model {
public:
    /// Lo abre, o aprovecha el que esté abierto. Al soltarlo devuelve la memoria.
    static std::shared_ptr<Model> open();
    ~Model();

    struct Output {
        std::vector<float> samples;
        std::vector<int> durations;  ///< De cada sonido, en unidades de kHop. La primera y la última son silencio.
    };
    Output say(const std::vector<int64_t>& tokens, const Recipe& recipe, double speed, std::stop_token stop);

private:
    Model();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff::voice
