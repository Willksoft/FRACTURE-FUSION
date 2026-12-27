#pragma once

#include "ff/mesh_ops.h"

namespace ff {

/// Responde rápido si un punto está dentro de una malla cerrada.
class InsideTester {
public:
    explicit InsideTester(TriMesh mesh);
    bool contains(const Vec3d& p) const;

private:
    size_t column(double value, int axis) const;

    TriMesh mesh_;
    // Los triángulos se reparten en una cuadrícula sobre el plano XY, y cada
    // consulta solo mira los que quedan en la vertical del punto.
    Vec2d origin_ = Vec2d::Zero(), cell_ = Vec2d::Ones();
    size_t resolution_ = 1;
    std::vector<int> cellStart_, cellTris_;
};

}  // namespace ff
