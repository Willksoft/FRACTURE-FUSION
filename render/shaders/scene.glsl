// Datos comunes a todos los shaders de la escena.
layout(push_constant) uniform Scene {
    mat4 viewProjection;
    vec4 cameraPosition;  // w: píxeles que ocupa un metro a un metro de distancia
    vec4 cameraRight;  // w: tamaño de los puntos en píxeles
    vec4 cameraUp;     // w: cuánto se acercan las líneas a la cámara (0 en la rejilla)
} scene;
