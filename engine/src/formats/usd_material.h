#pragma once

#include "formats/usd_stage.h"

#include "ff/image.h"

#include <Eigen/Geometry>

#include <array>

namespace ff::formats::usd {

/// Un material y lo que hay que saber de sus coordenadas.
struct Look {
    Material material;
    bool mapped = false;                                   ///< Usa imágenes.
    std::string uv;                                        ///< Nombre de sus coordenadas. Vacío: las normales.
    Eigen::Affine2f place = Eigen::Affine2f::Identity();   ///< Cambio que les hace.
    bool wraps = true;                                     ///< Las imágenes se repiten.
    std::string color;                                     ///< Datos de la malla de los que sale el color, si no es una imagen.
    bool animated = false;
};

/// Convierte los materiales de una escena USD, cada uno una sola vez.
class Looks {
public:
    Looks(Stage& stage, double time) : stage_(stage), time_(time) {}
    /// Nulo si no se entiende.
    const Look* of(const std::string& path);

private:
    /// De dónde sale un dato: un valor, o la salida de otro nodo.
    struct Input {
        Attr attr;
        ValuePtr value;
        PrimPtr shader;
        std::string output;
        explicit operator bool() const { return value || shader; }
    };
    /// Una imagen conectada a un dato.
    struct Picture {
        Place place;
        std::array<float, 4> scale{1, 1, 1, 1}, bias{0, 0, 0, 0};
        std::string space, output;
        int channel = -1;  ///< De 0 a 3, o -1 si es el color entero.
    };
    enum class Use { Color, Level };

    Input input(PrimPtr prim, std::string name, Look& look);
    std::optional<Look> read(const PrimPtr& material);
    std::optional<Picture> picture(const Input& in, Look& look);
    void coordinates(const PrimPtr& shader, Look& look);
    std::optional<Place> file(const Input& in);
    int32_t plain(const Place& place);
    /// La imagen ya multiplicada, sumada y pasada a gris si hace falta. `scale` queda con lo que falte por aplicar.
    int32_t adapted(Picture& p, Use use);
    int32_t normals(const Picture& p, float& amount);
    std::optional<Vec4> average(const Picture& p);
    const Image& pixels(const Place& place);

    Stage& stage_;
    double time_;
    std::map<std::string, std::optional<Look>> known_;
    std::map<Place, int32_t> images_;
    std::map<std::pair<Place, std::string>, int32_t> changed_;
    std::pair<Place, Image> last_;  ///< La última descodificada.
};

}  // namespace ff::formats::usd
