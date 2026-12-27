#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec4 vColor;
layout(location = 1) in vec3 vPosition;
layout(location = 0) out vec4 color;

void main() {
    // La rejilla del suelo se desvanece al alejarse del centro.
    float fade = scene.cameraUp.w > 0.0 ? 1.0 : 1.0 - smoothstep(4.0, 10.0, length(vPosition.xz));
    color = vec4(vColor.rgb, vColor.a * fade);
}
