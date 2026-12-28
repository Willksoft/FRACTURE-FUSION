#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 vColor;
layout(location = 0) out vec4 color;

void main() {
    // Cada punto se ilumina como una bola, con la misma luz principal que las mallas.
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r = dot(p, p);
    if (r > 1.0) discard;
    vec3 n = vec3(p.x, -p.y, sqrt(1.0 - r));
    vec3 key = normalize(vec3(-0.7, 0.9, 1.0));
    vec3 c = vColor * (1.6 * max(dot(n, key), 0.0) + 0.28 + 0.12 * n.y);
    c = c / (1.0 + c * 0.35);
    color = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
}
