#version 450
layout(location = 0) in float height;
layout(location = 0) out vec4 color;

void main() {
    vec3 c = mix(vec3(0.075, 0.080, 0.092), vec3(0.165, 0.176, 0.200), smoothstep(0.0, 1.0, height));
    // Un poco de ruido evita que el degradado se vea a franjas.
    float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
    color = vec4(c + dither / 255.0, 1.0);
}
