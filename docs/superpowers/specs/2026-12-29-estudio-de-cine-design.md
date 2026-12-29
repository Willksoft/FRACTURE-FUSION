# Estudio de cine

**Para qué.** Que cualquiera haga películas y series 3D realistas en un PC corriente, sin tarjeta gráfica
y sin pagar por minuto. Se escribe un guion; el programa monta la película; cada plano queda en nodos y se
puede retocar.

**Reglas.** Todo funciona sin internet una vez descargado. Lo que se descarga es de licencia libre, se pide
antes, se comprueba con su SHA-256 y se guarda en la carpeta de datos del usuario. La IA de internet es
siempre opcional, con la clave de quien la usa, y nunca se guarda en el proyecto.

## Piezas

| Pieza | Qué hace | Archivos |
|---|---|---|
| Tiempo y montaje | «Película» encadena planos; cada uno empieza en su fotograma 1. Solo se calcula el plano que se ve | `cooker.cpp`, `nodes/film.cpp`, `soundtrack.cpp` |
| Personas | «Persona»: cuerpo, cara, piel, pelo y ropa de MakeHuman (CC0), con esqueleto, gestos y boca | `people/`, `nodes/human.cpp`, `personas/` |
| Sonido y voz | Leer y mezclar sonido, reproducirlo, meterlo en el vídeo; «Voz» desde texto (Kokoro, Apache-2.0) o grabada, con los labios | `sound/`, `nodes/voice.cpp` |
| Imagen de cine | Piel, pelo y ojos creíbles; luz de fotografías de 360°; render rápido y que se puede reanudar | `render/` |
| Biblioteca | Descargas comprobadas: voces, y luces, materiales y muebles de Poly Haven (CC0) | `library.cpp`, `nodes/library.cpp` |
| Guion | Texto → decorados, personas, voces, cámaras y cortes | `screenplay/` |
| IA conectada | Un modelo local (Ollama y compatibles) o de internet escribe el guion y cambia la escena; servidor MCP para que otros asistentes manejen el programa | `assistant/`, `cli/mcp.cpp` |

## Contratos

**Tiempo.** `NodeType::inputFrame(params, entrada, fotograma)` dice en qué fotograma hace falta una entrada,
o nada si no hace falta. Los nodos que no lo definen piden todas en el fotograma actual.

**Habla.** «Voz» devuelve una geometría sin puntos. En `detail` lleva `ff::Mouth` del fotograma actual
(`ff/speech.h`), que «Persona» recibe por su entrada «Voz». Lo mismo con una grabación.

**Sonido.** `ff::soundtrack(grafo, nodo, carpeta)` recorre los nodos anteriores y devuelve qué suena y
cuándo, con los desplazamientos de «Película». Un nodo que suena define `NodeType::sound`.

**Aspecto.** `Material::skin` (0 a 1) activa la luz bajo la piel. `SceneSettings::environment` es el número
de una imagen de 360° y `environmentTurn` su giro.
