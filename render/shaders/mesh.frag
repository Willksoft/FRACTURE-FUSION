#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 vPosition;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vColor;
layout(location = 3) in vec2 vUv;
layout(location = 4) flat in int vImage;
layout(set = 0, binding = 0) uniform sampler2DArray images;
layout(location = 0) out vec4 color;

void main() {
    vec3 view = normalize(scene.cameraPosition.xyz - vPosition);
    vec3 n = normalize(vNormal);
    // El reverso de una superficie abierta se ilumina también, pero más apagado.
    float side = gl_FrontFacing ? 1.0 : -1.0;
    n *= side;
    vec3 painted = texture(images, vec3(vUv, float(max(vImage - 1, 0)))).rgb;
    vec3 base = vColor * (vImage > 0 ? pow(painted, vec3(2.2)) : vec3(1.0)) * (gl_FrontFacing ? 1.0 : 0.45);

    // Luz principal sobre el hombro izquierdo de la cámara, relleno cálido
    // desde abajo a la derecha y luz ambiente del cielo.
    vec3 key = normalize(view + scene.cameraUp.xyz * 0.9 - scene.cameraRight.xyz * 0.7);
    vec3 fill = normalize(scene.cameraRight.xyz - scene.cameraUp.xyz * 0.3 + view * 0.4);
    vec3 light = vec3(1.95, 1.90, 1.80) * max(dot(n, key), 0.0);
    light += vec3(0.20, 0.22, 0.28) * max(dot(n, fill), 0.0);
    light += mix(vec3(0.07, 0.065, 0.06), vec3(0.22, 0.25, 0.30), n.y * 0.5 + 0.5);

    vec3 h = normalize(key + view);
    float specular = pow(max(dot(n, h), 0.0), 40.0) * 0.18;
    float rim = pow(1.0 - max(dot(n, view), 0.0), 4.0) * 0.12;
    vec3 c = base * light + specular + rim * vec3(0.6, 0.7, 0.9);

    c = c / (1.0 + c * 0.35);  // comprime las zonas más claras
    color = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
}
