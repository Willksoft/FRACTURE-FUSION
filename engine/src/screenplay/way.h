#pragma once

#include "screenplay/places.h"

#include <memory>

namespace ff::screenplay {

/// El suelo de un decorado visto desde arriba: por dónde se puede pasar sin tropezar.
class Floor {
public:
    /// Calcula los muebles para saber lo que ocupan. Los que fallen se dan por inexistentes.
    static std::shared_ptr<const Floor> of(const Place& place, const Registry& registry);

    /// Puntos por los que ir de un sitio a otro rodeando los muebles y a quienes están en `people`.
    /// El último es `to`. Si no hay forma de llegar sin tropezar, va recto.
    std::vector<Vec3> route(const Vec3& from, const Vec3& to, const std::vector<Vec3>& people) const;
    /// El sitio libre más cercano donde cabe alguien de pie.
    Vec3 clear(const Vec3& at, const std::vector<Vec3>& people) const;
    /// Metros hasta el mueble más cercano, con un tope de uno.
    float room(const Vec3& at) const;

private:
    static constexpr float kCell = 0.05f;
    size_t index(int x, int z) const { return size_t(z) * size_t(width_) + size_t(x); }
    Vec3 center(int x, int z) const { return {origin_.x() + (float(x) + 0.5f) * kCell, 0, origin_.y() + (float(z) + 0.5f) * kCell}; }
    float roomWith(const Vec3& at, const std::vector<Vec3>& people) const;

    Vec2 origin_ = Vec2::Zero();
    int width_ = 0, depth_ = 0;
    std::vector<float> room_;
};

}  // namespace ff::screenplay
