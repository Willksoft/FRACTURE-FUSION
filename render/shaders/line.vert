#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 normal;
layout(location = 2) in vec4 color;
layout(location = 0) out vec4 vColor;
layout(location = 1) out vec3 vPosition;

void main() {
    // Acercar un poco las líneas evita que se confundan con la superficie que recorren.
    vec3 p = mix(position, scene.cameraPosition.xyz, scene.cameraUp.w);
    vPosition = position;
    vColor = color;
    gl_Position = scene.viewProjection * vec4(p, 1.0);
}
