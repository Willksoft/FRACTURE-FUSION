// Fotografía de 360° que rodea la escena. Sin ella, la imagen es de un píxel.
// Capa 0: como se ve en pantalla. Capa 1: luz que recibe una superficie.
layout(set = 0, binding = 1) uniform sampler2DArray panorama;

bool hasPanorama() { return textureSize(panorama, 0).x > 1; }

vec2 around(vec3 d) { return vec2(atan(d.x, -d.z) / 6.2831853 + 0.5, acos(clamp(d.y, -1.0, 1.0)) / 3.1415927); }

vec3 panoramaLight(vec3 n) {
    vec3 root = textureLod(panorama, vec3(around(n), 1.0), 0.0).rgb;
    return root * root * 8.0;
}
