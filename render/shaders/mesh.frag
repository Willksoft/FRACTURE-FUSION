#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
#include "panorama.glsl"
layout(location = 0) in vec3 vPosition;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vColor;
layout(location = 3) in vec2 vUv;
layout(location = 4) flat in int vImage;
layout(location = 5) flat in int vDetail;
layout(location = 6) in float vPaint;
layout(set = 0, binding = 0) uniform sampler2DArray images;
layout(location = 0) out vec4 color;

// Normal cambiada por el mapa de normales. Las direcciones de la imagen salen de
// cómo cambian la posición y la coordenada entre píxeles vecinos.
vec3 detailed(vec3 n, vec3 texel) {
    vec2 uv = vec2(vUv.x, 1.0 - vUv.y);
    vec3 px = dFdx(vPosition), py = dFdy(vPosition);
    vec2 ux = dFdx(uv), uy = dFdy(uv);
    vec3 a = cross(py, n), b = cross(n, px);
    float side = dot(px, a) < 0.0 ? -1.0 : 1.0;
    vec3 right = (a * ux.x + b * uy.x) * side, up = (a * ux.y + b * uy.y) * side;
    float size = max(dot(right, right), dot(up, up));
    if (size <= 0.0) return n;
    vec3 c = texel * (255.0 / 127.5) - 128.0 / 127.5;
    return normalize((right * c.x + up * c.y) * inversesqrt(size) + n * max(c.z, 0.01));
}

void main() {
    vec3 view = normalize(scene.cameraPosition.xyz - vPosition);
    vec3 n = normalize(vNormal);
    vec3 texel = texture(images, vec3(vUv, float(max(vDetail - 1, 0)))).rgb;
    if (vDetail > 0) n = detailed(n, texel);
    // El reverso de una superficie abierta se ilumina también, pero más apagado.
    float side = gl_FrontFacing ? 1.0 : -1.0;
    n *= side;
    vec4 sampled = texture(images, vec3(vUv, float(max(vImage - 1, 0))));
    if (vImage > 0 && sampled.a < 0.4) discard;  // hojas, pelo
    vec3 picture = sampled.rgb;
    vec3 base = vColor * (vImage > 0 ? mix(pow(picture, vec3(2.2)), vec3(1.0), vPaint) : vec3(1.0)) * (gl_FrontFacing ? 1.0 : 0.45);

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
    if (hasPanorama()) light = light * 0.2 + panoramaLight(n);
    vec3 c = base * light + specular + rim * vec3(0.6, 0.7, 0.9);

    c = c / (1.0 + c * 0.35);  // comprime las zonas más claras
    color = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
}
