#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in float size;
layout(location = 2) in vec4 color;
layout(location = 0) out vec3 vColor;

void main() {
    vColor = pow(color.rgb, vec3(2.2));
    gl_Position = scene.viewProjection * vec4(position, 1.0);
    // Las partículas tienen un tamaño real; los puntos sueltos, uno fijo.
    gl_PointSize = size > 0.0 && scene.cameraRight.w > 1.0
        ? clamp(size * scene.cameraPosition.w / max(gl_Position.w, 1e-4), 1.0, scene.cameraUp.w)
        : scene.cameraRight.w;
}
