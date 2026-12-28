#version 450
#extension GL_GOOGLE_include_directive : require
#include "volume.glsl"
layout(location = 0) in vec3 texturePosition;
layout(location = 1) in float spacing;
layout(location = 0) out vec4 color;

void main() {
    if (any(lessThan(texturePosition, vec3(0))) || any(greaterThan(texturePosition, vec3(1)))) discard;
    vec4 s = texture(field, texturePosition);
    float heat = s.g;
    float thickness = s.r * s.r * volume.origin.w * spacing;
    float alpha = 1.0 - exp(-thickness);
    vec3 smoke = pow(volume.color.rgb * (0.16 + 1.0 * s.b), vec3(1.0 / 2.2));
    // De rojo oscuro a amarillo casi blanco, según el calor.
    vec3 flame = clamp(vec3(heat * 3.0, heat * 2.2 - 0.45, heat * 2.0 - 1.15), 0.0, 1.0);
    float glow = 1.0 - exp(-heat * heat * spacing * 9.0);
    // El color ya va multiplicado por la opacidad: así la llama suma luz.
    color = vec4(smoke * alpha + flame * glow, max(alpha, glow * 0.6));
}
