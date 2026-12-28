// Datos de un volumen de humo o fuego. Mismo contenido que VolumeData en C++.
layout(set = 0, binding = 0) uniform sampler3D field;  // raíz de la densidad, calor y luz que llega
layout(set = 0, binding = 1) uniform VolumeData {
    vec4 origin;  // w: densidad máxima por opacidad
    vec4 extent;  // w: número de planos
    vec4 color;
} volume;
