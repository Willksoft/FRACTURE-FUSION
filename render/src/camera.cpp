#include "ff/render/camera.h"

#include "ff/look.h"

#include <algorithm>
#include <cmath>

namespace ff {
namespace {

struct Axes {
    Vec3 forward, right, up;
};

Axes axesOf(const OrbitCamera& c) {
    const Vec3 forward(-std::sin(c.yaw) * std::cos(c.pitch), -std::sin(c.pitch), -std::cos(c.yaw) * std::cos(c.pitch));
    const Vec3 right(std::cos(c.yaw), 0, -std::sin(c.yaw));
    const Vec3 up = right.cross(forward);
    const float a = std::cos(c.roll), b = std::sin(c.roll);
    return {forward, right * a - up * b, right * b + up * a};
}

}  // namespace

std::optional<OrbitCamera> OrbitCamera::of(const SceneSettings& scene) {
    const Vec3 way = scene.target - scene.camera;
    if (!scene.hasCamera || !(way.norm() > 1e-4f)) return std::nullopt;
    OrbitCamera c;
    c.target = scene.target;
    c.distance = way.norm();
    const Vec3 forward = way / c.distance;
    c.pitch = std::asin(std::clamp(-forward.y(), -1.f, 1.f));
    c.yaw = std::atan2(-forward.x(), -forward.z());
    c.fov = scene.fov * float(kPi) / 180;
    c.roll = scene.roll * float(kPi) / 180;
    return c;
}

void OrbitCamera::orbit(float dYaw, float dPitch) {
    yaw = std::remainder(yaw + dYaw, float(2 * kPi));
    constexpr float limit = float(kPi / 2) - 0.01f;
    pitch = std::clamp(pitch + dPitch, -limit, limit);
}

void OrbitCamera::pan(float right, float up) {
    const Axes axes = axesOf(*this);
    const float height = 2 * std::tan(fov / 2) * distance;
    target += (axes.right * right + axes.up * up) * height;
}

void OrbitCamera::dolly(float factor) { distance = std::clamp(distance * factor, 1e-3f, 1e6f); }

void OrbitCamera::frame(const Bounds& bounds, float aspect) {
    if (!bounds.valid()) return;
    const Axes axes = axesOf(*this);
    const float tanY = std::tan(fov / 2), tanX = tanY * std::max(aspect, 1e-3f);
    target = bounds.center();
    // La distancia mínima a la que las ocho esquinas quedan dentro de la imagen.
    float needed = 1e-3f;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner = Vec3(i & 1 ? bounds.max.x() : bounds.min.x(), i & 2 ? bounds.max.y() : bounds.min.y(),
                                 i & 4 ? bounds.max.z() : bounds.min.z()) - target;
        const float side = std::max(std::abs(corner.dot(axes.right)) / tanX, std::abs(corner.dot(axes.up)) / tanY);
        needed = std::max(needed, 1.1f * side - corner.dot(axes.forward));
    }
    distance = std::min(needed, 1e6f);
}

Vec3 OrbitCamera::position() const { return target - axesOf(*this).forward * distance; }

Mat4 OrbitCamera::view() const {
    const Axes axes = axesOf(*this);
    const Vec3 eye = position();
    Mat4 m = Mat4::Identity();
    m.block<1, 3>(0, 0) = axes.right.transpose();
    m.block<1, 3>(1, 0) = axes.up.transpose();
    m.block<1, 3>(2, 0) = -axes.forward.transpose();
    m(0, 3) = -axes.right.dot(eye);
    m(1, 3) = -axes.up.dot(eye);
    m(2, 3) = axes.forward.dot(eye);
    return m;
}

Mat4 OrbitCamera::projection(float aspect) const {
    const float nearZ = distance * 0.01f, farZ = distance * 100.f, scale = 1 / std::tan(fov / 2);
    Mat4 m = Mat4::Zero();
    m(0, 0) = scale / std::max(aspect, 1e-3f);
    m(1, 1) = -scale;
    m(2, 2) = farZ / (nearZ - farZ);
    m(2, 3) = nearZ * farZ / (nearZ - farZ);
    m(3, 2) = -1;
    return m;
}

}  // namespace ff
