#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 uv;
layout(location = 0) out vec3 vPosition;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vColor;
layout(location = 3) out vec2 vUv;
layout(location = 4) flat out int vImage;  // 0: ninguna
layout(location = 5) flat out int vDetail;  // mapa de normales, 0: ninguno
layout(location = 6) out float vPaint;      // cuánto tapa la pintura a la imagen

void main() {
    vPosition = position;
    vNormal = normal.xyz;
    vColor = pow(color.rgb, vec3(2.2));
    vUv = vec2(uv.x, 1.0 - uv.y);
    int code = int(round(normal.w * 32767.0));
    vImage = code % 257;
    vPaint = float(code / 257) / 126.0;
    vDetail = int(round(color.a * 255.0));
    gl_Position = scene.viewProjection * vec4(position, 1.0);
}
