// Redes neuronales pequeñas para retocar imágenes. Se calculan en el procesador,
// sin bibliotecas aparte. Los modelos se preparan con tools/convertir_modelo.py.
#pragma once

#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ff::ai {

/// Imagen de varios canales: todos los puntos del primero, luego los del segundo…
struct Tensor {
    int channels = 0, height = 0, width = 0;
    std::vector<float> values;

    Tensor() = default;
    Tensor(int c, int h, int w) : channels(c), height(h), width(w), values(size_t(c) * size_t(h) * size_t(w)) {}
    size_t area() const { return size_t(height) * size_t(width); }
    float* plane(int c) { return values.data() + size_t(c) * area(); }
    const float* plane(int c) const { return values.data() + size_t(c) * area(); }
};

/// Lista de operaciones con sus pesos. Se puede usar desde varios hilos.
class Net {
public:
    /// Lanza std::runtime_error si el modelo no es válido.
    explicit Net(std::string_view file);

    /// El mismo resultado con cualquier número de hilos. Lanza std::runtime_error
    /// si la imagen no sirve o si se interrumpe.
    Tensor run(Tensor input, std::stop_token stop = {}) const;
    int inputChannels() const { return steps_.front().channels; }

    /// Modelo que acompaña al programa, por su nombre sin extensión.
    static std::shared_ptr<const Net> shared(const std::string& name);

private:
    enum class Op { Input, Conv, Relu, Relu6, Prelu, Sigmoid, Halve, Double, Like, Repeat, Add, Join, Shuffle };
    struct Step {
        Op op;
        std::vector<int> inputs;  ///< Pasos de los que toma los datos.
        int channels = 0;         ///< Los que entrega.
        int size = 1;             ///< Lado del filtro, o cuántas veces se amplía.
        int gap = 1;              ///< Separación entre los puntos del filtro.
        int stride = 1;           ///< Con 2, el resultado mide la mitad.
        bool alone = false;       ///< Cada canal se filtra por separado.
        bool eight = false;       ///< Pesos guardados en 8 bits.
        std::vector<float> weights, bias;
        int lastUse = 0;
    };
    std::vector<Step> steps_;
};

}  // namespace ff::ai
