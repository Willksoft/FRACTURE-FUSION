#pragma once

#include "ff/texture.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace ff {

/// Fotografía de 360° que rodea e ilumina la escena. La dirección Y es el centro
/// de arriba, y el centro de la imagen queda hacia -Z.
class SkyPhoto {
public:
    /// `turn` en grados. La luz se ajusta para que cualquier fotografía ilumine más o
    /// menos lo mismo, y después se multiplica por `strength`.
    SkyPhoto(std::shared_ptr<const Texture> image, float turn, float strength);

    /// Luz que llega desde una dirección, con todo el detalle de la imagen.
    Vec3 sharp(const Vec3& direction) const;
    /// Lo mismo en el tamaño reducido que se usa para iluminar.
    Vec3 light(const Vec3& direction) const { return map_[cellOf(direction)]; }
    /// Probabilidad de que choose() dé esa dirección, por estereorradián.
    float pdf(const Vec3& direction) const { return density_[cellOf(direction)]; }
    /// Dirección al azar, más a menudo donde hay más luz. Los números van de 0 a 1.
    Vec3 choose(float pick, float a, float b, Vec3& light, float& pdf) const;
    /// Luz que recibe una superficie horizontal sin nada encima, dividida entre pi.
    const Vec3& onGround() const { return ground_; }
    /// Luz media de todas las direcciones.
    const Vec3& average() const { return average_; }

private:
    size_t cellOf(const Vec3& direction) const;

    std::shared_ptr<const Texture> image_;
    int width_ = 0, height_ = 0;
    float turn_, scale_ = 1;
    std::vector<Vec3> map_;
    std::vector<float> density_;
    struct Slot {
        float keep;     ///< Parte del hueco que es suya; el resto es de `other`.
        int32_t other;
    };
    std::vector<Slot> slots_;  ///< Sorteo de Walker: elige una celda en un solo paso.
    Vec3 ground_ = Vec3::Zero(), average_ = Vec3::Zero();
};

}  // namespace ff
