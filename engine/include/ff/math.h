#pragma once

#include <Eigen/Core>
#include <Eigen/Geometry>

#include <limits>

namespace ff {

using Vec2 = Eigen::Vector2f;
using Vec2d = Eigen::Vector2d;
using Vec3 = Eigen::Vector3f;
using Vec3d = Eigen::Vector3d;
using Vec4 = Eigen::Vector4f;
using Mat4 = Eigen::Matrix4f;

inline constexpr double kPi = 3.14159265358979323846;

/// Caja alineada con los ejes que envuelve un conjunto de puntos.
struct Bounds {
    Vec3 min = Vec3::Constant(std::numeric_limits<float>::max());
    Vec3 max = Vec3::Constant(std::numeric_limits<float>::lowest());

    void expand(const Vec3& p) {
        min = min.cwiseMin(p);
        max = max.cwiseMax(p);
    }
    bool valid() const { return (min.array() <= max.array()).all(); }
    Vec3 center() const { return valid() ? Vec3((min + max) * 0.5f) : Vec3(Vec3::Zero()); }
    Vec3 size() const { return valid() ? Vec3(max - min) : Vec3(Vec3::Zero()); }
    float diagonal() const { return size().norm(); }
};

}  // namespace ff
