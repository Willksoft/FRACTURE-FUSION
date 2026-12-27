#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 normal;
layout(location = 2) in vec4 color;
layout(location = 0) out vec3 vPosition;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vColor;

void main() {
    vPosition = position;
    vNormal = normal.xyz;
    vColor = pow(color.rgb, vec3(2.2));
    gl_Position = scene.viewProjection * vec4(position, 1.0);
}
