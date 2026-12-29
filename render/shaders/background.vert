#version 450
layout(location = 0) out float height;
layout(location = 1) out vec2 place;

void main() {
    // Un solo triángulo que cubre toda la pantalla.
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    height = 1.0 - p.y;
    place = p * 2.0 - 1.0;
    gl_Position = vec4(p * 2.0 - 1.0, 1.0, 1.0);
}
