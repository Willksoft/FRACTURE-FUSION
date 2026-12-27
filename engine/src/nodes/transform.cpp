#include "nodes/nodes.h"

#include <algorithm>

namespace ff::nodes {
namespace {

Geometry transform(CookContext& c) {
    Geometry g = c.input(0);
    const Vec3d scale = c.getVec3("scale").cast<double>() * c.getFloat("uniform_scale");
    const Vec3d angles = c.getVec3("rotate").cast<double>() * (kPi / 180.0);
    const Vec3d pivot = c.getVec3("pivot").cast<double>(), move = c.getVec3("translate").cast<double>();
    using Eigen::AngleAxisd;
    const Eigen::Matrix3d linear = (AngleAxisd(angles.z(), Vec3d::UnitZ()) * AngleAxisd(angles.y(), Vec3d::UnitY()) *
                                    AngleAxisd(angles.x(), Vec3d::UnitX())).toRotationMatrix() * scale.asDiagonal();
    for (Vec3& p : g.editPositions())
        p = (linear * (p.cast<double>() - pivot) + pivot + move).cast<float>();

    if (linear.determinant() < 0) {
        // Una escala negativa refleja el objeto: se invierte cada cara para que siga mirando hacia fuera.
        auto vertices = g.vertices();
        const auto starts = g.primStarts();
        for (size_t i = 0; i + 1 < starts.size(); ++i)
            std::reverse(vertices.begin() + starts[i], vertices.begin() + starts[i + 1]);
        g.setTopology(starts, std::move(vertices));
    }
    return g;
}

}  // namespace

void registerTransform(Registry& registry) {
    registry.add({.id = "transform", .label = "Transformar", .category = category::modify,
                  .description = "Escala, gira y mueve, en ese orden.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::vector("translate", "Mover", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::vector("rotate", "Girar (grados)", Vec3(0, 0, 0), -180, 180),
                             ParamSpec::vector("scale", "Escala por eje", Vec3(1, 1, 1), -3, 3),
                             ParamSpec::real("uniform_scale", "Escala", 1, 0.01, 5),
                             ParamSpec::vector("pivot", "Centro de giro", Vec3(0, 0, 0), -5, 5)},
                  .cook = transform, .externalKey = {}});
}

}  // namespace ff::nodes
