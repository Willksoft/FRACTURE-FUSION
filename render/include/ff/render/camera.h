#pragma once

#include "ff/math.h"

#include <optional>

namespace ff {

struct SceneSettings;

/// Cámara que gira alrededor de un punto. El eje Y es la vertical.
class OrbitCamera {
public:
    Vec3 target = Vec3::Zero();
    float distance = 5;
    float yaw = 0.7f;     ///< Radianes alrededor de la vertical.
    float pitch = 0.45f;  ///< Radianes sobre el horizonte.
    float fov = 0.6f;     ///< Campo de visión vertical, en radianes.
    float roll = 0;       ///< Inclinación hacia la derecha, en radianes.

    /// La misma vista que la cámara de una escena. Vacío si la escena no tiene.
    static std::optional<OrbitCamera> of(const SceneSettings& scene);

    void orbit(float dYaw, float dPitch);
    /// Desplaza la vista. Las cantidades son fracciones de la altura de la ventana.
    void pan(float right, float up);
    /// Un factor menor que 1 acerca la cámara.
    void dolly(float factor);
    /// Encuadra un objeto entero sin cambiar el ángulo de vista.
    void frame(const Bounds& bounds, float aspect);

    Vec3 position() const;
    Mat4 view() const;
    /// Proyección para Vulkan: Y hacia abajo y profundidad de 0 a 1.
    Mat4 projection(float aspect) const;
};

}  // namespace ff
