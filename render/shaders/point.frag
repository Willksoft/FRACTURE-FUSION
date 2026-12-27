#version 450
layout(location = 0) in vec3 vColor;
layout(location = 0) out vec4 color;

void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r = dot(p, p);
    if (r > 1.0) discard;
    color = vec4(vColor * (1.0 - 0.45 * r), 1.0);
}
