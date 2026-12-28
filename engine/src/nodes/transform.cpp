#include "nodes/nodes.h"

#include <algorithm>
#include <cmath>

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

    // La rejilla del humo no se puede girar ni estirar: solo se mueve y cambia de tamaño entera.
    const Eigen::Matrix3d even = linear(0, 0) * Eigen::Matrix3d::Identity();
    if (!g.volumes.empty() && (linear(0, 0) <= 0 || !linear.isApprox(even, 1e-6)))
        c.warn("El humo solo se puede mover y escalar por igual en los tres ejes; el giro se ha ignorado");
    const double size = std::cbrt(std::abs(linear.determinant()));
    for (auto& v : g.volumes) {
        auto moved = std::make_shared<Volume>(*v);
        const Vec3d half = v->extent().cast<double>() / 2, center = v->origin.cast<double>() + half;
        moved->voxel = float(v->voxel * size);
        moved->origin = (linear * (center - pivot) + pivot + move - half * size).cast<float>();
        moved->opacity = size > 0 ? float(v->opacity / size) : 0;
        v = std::move(moved);
    }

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
