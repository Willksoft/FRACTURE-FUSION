#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
#include "volume.glsl"
layout(location = 0) out vec3 texturePosition;
layout(location = 1) out float spacing;

const vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));

void main() {
    // Planos de frente a la cámara, del más lejano al más cercano.
    vec3 right = scene.cameraRight.xyz, up = scene.cameraUp.xyz, back = cross(right, up);
    vec3 halfSize = volume.extent.xyz * 0.5;
    float wide = dot(abs(right), halfSize), high = dot(abs(up), halfSize), deep = dot(abs(back), halfSize);
    spacing = 2.0 * deep / volume.extent.w;
    vec2 corner = corners[gl_VertexIndex % 6];
    float along = -deep + (float(gl_VertexIndex / 6) + 0.5) * spacing;
    vec3 position = volume.origin.xyz + halfSize + right * corner.x * wide + up * corner.y * high + back * along;
    texturePosition = (position - volume.origin.xyz) / volume.extent.xyz;
    gl_Position = scene.viewProjection * vec4(position, 1.0);
}
