#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
#include "panorama.glsl"
layout(location = 0) in float height;
layout(location = 1) in vec2 place;
layout(location = 0) out vec4 color;

void main() {
    vec3 c = mix(vec3(0.075, 0.080, 0.092), vec3(0.165, 0.176, 0.200), smoothstep(0.0, 1.0, height));
    if (hasPanorama()) {
        mat4 m = scene.viewProjection;
        float wide = length(vec3(m[0][0], m[1][0], m[2][0])), tall = length(vec3(m[0][1], m[1][1], m[2][1]));
        vec3 forward = cross(scene.cameraUp.xyz, scene.cameraRight.xyz);
        c = textureLod(panorama, vec3(around(normalize(forward + scene.cameraRight.xyz * place.x / wide - scene.cameraUp.xyz * place.y / tall)), 0.0), 0.0).rgb;
    }
    // Un poco de ruido evita que el degradado se vea a franjas.
    float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
    color = vec4(c + dither / 255.0, 1.0);
}
