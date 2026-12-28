#pragma once

#include "ff/geometry.h"
#include "physics/bonds.h"

#include <functional>
#include <memory>

namespace ff {

struct RigidSettings {
    Vec3 gravity{0, -9.81f, 0};
    bool ground = true;
    float groundHeight = 0;
    bool anchorToGround = false;  ///< Lo que toca el suelo al empezar no se mueve.
    double strength = 0;          ///< kN·s por m² que aguanta una unión. 0: piezas sueltas.
    double spread = 0.5;          ///< Parte del golpe que pasa de cada pieza a la siguiente.
    float density = 1000;         ///< kg por m³.
    float friction = 0.6f;
    float bounce = 0.1f;
    int substeps = 4;             ///< Pasos de cálculo por fotograma.
};

/// Posición y movimiento de una pieza en un fotograma.
struct PieceState {
    Vec3 position = Vec3::Zero();                              ///< De su centro.
    Eigen::Quaternionf rotation = Eigen::Quaternionf::Identity();
    Vec3 velocity = Vec3::Zero(), spin = Vec3::Zero();
};

/// Piezas sólidas que caen, chocan y se despegan. Da siempre el mismo
/// resultado, con cualquier número de núcleos.
class RigidWorld {
public:
    struct Piece {
        std::vector<Vec3> hull;  ///< Puntos respecto al centro.
        Vec3 center = Vec3::Zero(), velocity = Vec3::Zero();
        bool anchored = false;
    };
    RigidWorld(std::vector<Piece> pieces, std::vector<Bond> bonds, const Geometry* obstacle,
               const RigidSettings& settings);
    ~RigidWorld();

    /// Fuerza en newtons sobre una pieza.
    struct Push {
        int32_t piece;
        Vec3 force, at;
    };
    /// Fuerzas que dependen de dónde está cada pieza. Se piden en cada paso.
    using Forces = std::function<void(const std::vector<PieceState>&, std::vector<Push>&)>;
    float mass(int32_t piece) const;

    /// Lleva el obstáculo a su sitio de golpe, sin empujar.
    void placeObstacle(const Eigen::Isometry3f& obstacle);
    /// Avanza un fotograma. El obstáculo se mueve hasta la posición indicada.
    void step(double seconds, const Eigen::Isometry3f& obstacle, const Forces& forces = {});
    std::vector<PieceState> state() const;
    size_t bondCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
