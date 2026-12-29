# FRACTURE-FUSION

Programa de escritorio para crear, romper, simular y retocar escenas 3D mediante nodos. Cada
nodo hace una operación y el resultado se actualiza al cambiar cualquier valor. Motor,
renderizador e interfaz propios, en C++20, Qt 6 y Vulkan. Pensado para equipos modestos.

![Un muro fracturado por un impacto, con su red de nodos](docs/images/ventana.png)

![Una hoguera, agua y una escalera hecha con Python, en el render final](docs/images/render.jpg)

![Un muro de ladrillo con textura que se rompe](docs/images/texturas.jpg)

![Render retocado con nodos de composición](docs/images/composicion.jpg)

![Un personaje movido con huesos y recortado a mano](docs/images/personajes.jpg)

## Qué hace

- **Modelar:** formas básicas, extruir, doblar, subdividir, remallar, reducir, repetir, reflejar, ruido, combinar formas (unir, restar, intersecar) y pintar con pincel color, relieve o máscaras.
- **Terrenos y plantas:** terreno con erosión, curvas, barrido, hierba, pelo y árboles.
- **De una imagen a un objeto 3D:** con una foto, o varias desde distintos lados, sale en segundos una malla cerrada con sus colores; las tazas y los jarrones, huecos. Con una sola foto van bien los objetos redondos; un mueble necesita también la de lado. `ffusion-cli compara` mide cuánto se parece un modelo a su imagen y dice en metros qué corregir; `ajusta` afina las medidas solo. El método completo, para cualquier IA con terminal, está en [`skills/imagen-a-3d`](skills/imagen-a-3d/SKILL.md).
- **Destruir:** fractura Voronoi y separar piezas.
- **Simular:** cuerpos rígidos, telas, cuerpos blandos, partículas, humo y fuego, y líquidos en los que flotan los objetos.
- **Animar:** línea de tiempo y fotogramas clave en cualquier valor numérico.
- **Personajes:** abre los de archivos GLTF y FBX con sus huesos, gestos y materiales, y mueve cualquier malla con huesos propios: girarlos o llevar la punta a un lugar. Los pesos se pueden pintar.
- **Aspecto:** materiales (metal, vidrio, luz propia), texturas de color, rugosidad y relieve, mapas de normales, sol, cielo y cámara.
- **Render final:** trazado de caminos con la tarjeta gráfica o, si no la hay, con el procesador, imagen a imagen o animación.
- **Película realista sin tarjeta gráfica:** luz de fotografías de 360°, piel, pelo, desenfoque de movimiento y color de cine, sin parpadeo entre fotogramas. Si se corta, sigue por donde iba, y se puede repartir entre varios ordenadores.
- **Luces, materiales y muebles reales:** una lista de 76 para descargar de [Poly Haven](https://polyhaven.com), gratuitos y de dominio público (CC0). Solo se descarga lo que se pide.
- **IA en el propio equipo, sin internet:** limpiar el grano de los renders, quitar el fondo, sacar la profundidad de una foto, convertirla en relieve 3D y ampliar imágenes.
- **Componer imágenes:** renders con opacidad y distancia, mezclas, máscaras, corrección de color, desenfoque, resplandor, enfoque y niebla por distancia, quitar fondos de color, recorte a mano animado, seguimiento de puntos y de cámara 3D en vídeo, estabilizar, texto y secuencias.
- **Programar:** nodo de expresiones, rápido y sin permisos; nodo con código Python, nodos propios en archivos `.py` y proyectos desde un programa.
- **Archivos:** lee OBJ, STL, PLY, GLB, GLTF, FBX, USD y Alembic, y volúmenes VDB; guarda OBJ, STL, PLY, GLB, USD (`.usda`) y Alembic, y el humo y el fuego en VDB. La animación va entera en un archivo USD o Alembic, o en uno por fotograma en los demás. Imágenes en PNG, JPG, HDR y EXR, este con distancia y normales. Vídeo AVI y, con [ffmpeg](https://ffmpeg.org) instalado, MP4, MOV, MKV y WEBM.

Limitaciones actuales:

- Las simulaciones, la composición y la IA usan el procesador, no la tarjeta gráfica.
- El render con tarjeta gráfica solo se ha probado con una simulada. Si falla o la escena no cabe en ella, sigue el procesador.
- El esqueleto de un archivo no se puede retocar, solo reproducir.
- El USD se guarda como texto: una animación larga con mucho detalle ocupa cientos de MB. En Alembic ocupa mucho menos.
- De un VDB lee humo y fuego, no superficies.
- Del USD no se leen clips, MaterialX ni superficies de subdivisión, y los materiales animados quedan fijos. Si la malla cambia de caras durante la animación, se usa la del primer fotograma.
- El relieve por altura no se guarda en GLB ni en USD; los mapas de normales, sí.
- El AVI llega hasta 2 GB.
- La IA de profundidad sabe qué está delante de qué, pero no cuántos metros hay, y el relieve solo tiene lo que se ve en la foto.
- Al seguir la cámara de un vídeo no se corrige la distorsión de la lente ni se admite zoom, y los objetos añadidos no dejan sombra sobre él.
- A las personas todavía no se les puede poner barba ni bigote, y su pelo es una malla con foto: muy de cerca se notan las caras planas.
- En Python no se pueden escribir simulaciones que dependan del fotograma anterior.

## Uso

| Acción | Cómo |
|---|---|
| Añadir un nodo | `Tab` o botón derecho en el editor |
| Conectar | Arrastrar de un círculo a otro |
| Desconectar | Soltar el cable en el vacío |
| Ver un nodo en 3D | Su icono de ojo, doble clic o `V` |
| Girar, desplazar y acercar la vista | Arrastrar, botón central, rueda |
| Encuadrar | `F` |
| Reproducir o parar | `Espacio` |
| Animar un valor | El rombo que hay a su lado |
| Render final | `F12` |
| Exportar | `Ctrl+E` |

En *Archivo → Ejemplos* hay proyectos para empezar.

También funciona sin ventana:

```sh
ffusion-cli info examples/muro-impacto.ffp
ffusion-cli export examples/cubo-roto.ffp --set fractura.pieces=200 -o piezas.obj
ffusion-cli render examples/roca.ffp -o roca.png --size 1920x1080
ffusion-cli render examples/hoguera.ffp --frames 1-96 --final -o hoguera.png
ffusion-cli render examples/composicion.ffp -o composicion.png
ffusion-cli download luz lebombo
ffusion-cli film mi-escena.ffp -o mi-escena.mp4 --frames 1-240 --quality normal
```

## Hacer una película

El programa se abre en el panel **Estudio**. En *Guion* se escribe la historia y *Hacer la película*
prepara los decorados, las personas, las voces, los sonidos, las cámaras y los cortes. El resultado
son nodos normales: en la pestaña *Nodos* se puede cambiar todo.

```text
PERSONAJES
Ana: mujer de 32 años, pelo largo castaño, jersey rojo
Luis: hombre de 60 años, pelo gris corto, camisa azul, voz grave

INT. SALÓN - ATARDECER

Ana está sentada en el sofá. Luis entra por la puerta.

ANA
(sorprendida)
¿Papá? No te esperaba hasta mañana.

PRIMER PLANO DE LUIS
MÚSICA: triste
FUNDIDO A NEGRO.
```

| En el guion | Lo que entiende |
|---|---|
| Lugares | `INT.` salón, cocina, dormitorio, oficina, biblioteca, bar, sótano, pasillo; `EXT.` calle, parque, playa, desierto |
| Momento | Día, atardecer o noche |
| Acciones | Entrar, salir, sentarse, levantarse, caminar, correr, acercarse, alejarse, mirar, saludar, señalar, asentir, negar, pensar... |
| Emociones | Alegre, triste, enfadado, asustado, sorprendido, serio |
| Planos | `PLANO GENERAL`, `PLANO MEDIO DE ANA`, `PRIMER PLANO DE ANA`. Si no se indican, los elige |
| Sonido | `MÚSICA:` y `SONIDO:` con una descripción o un archivo |

En *Crear* se añaden personas, muebles y objetos con una frase: «una mujer mayor con abrigo rojo que
diga «Buenas noches» y una taza azul». En *Sonido* hay más de 40 efectos de cine y músicas hechos desde cero,
con intensidad, tamaño, material, distancia, reverberación y variaciones, que se guardan en WAV de
48 kHz y 24 bits, de uno en uno o cientos a la vez.

La **IA es opcional**: escribe guiones, modela lo que no está en la lista y cambia la escena cuando se
le pide («que sea de noche»). Puede funcionar dentro del equipo, sin cuenta ni internet, tras una
descarga de 3 GB (Qwen3-VL 4B con llama.cpp); con Ollama u otro servicio compatible; o con Claude y una clave propia,
que nunca se guarda en el proyecto. Con un servicio de internet, se le envían la petición y la
descripción de la escena.

```sh
ffusion-cli idea "una nieta descubre que su abuelo fue astronauta" -o guion.txt
ffusion-cli guion guion.txt -o pelicula.ffp
ffusion-cli cambia "que sea de noche" --proyecto pelicula.ffp
ffusion-cli crea "un robot y una mesa de madera" -o escena.ffp
ffusion-cli sonido "explosión enorme lejos" --variaciones 20 -o explosion.wav
```

## Tu personaje, tu toma y un efecto

En *Estudio > Efectos* se trae un personaje, un modelo o una toma grabada, y se dice qué le pasa. No
hace falta IA:

| Se escribe | Qué hace |
|---|---|
| que arda, que eche humo negro | Simula fuego, pavesas y humo desde el personaje, aunque se mueva |
| que se desintegre en ceniza | El cuerpo se deshace y se lo lleva el viento |
| que se rompa en pedazos, que explote | Lo fractura y cae, o salta con una bola de fuego |
| aura de energía azul, que suelte chispas | Partículas con luz propia |
| holograma verde, de oro, de metal, de hielo, de cristal, de piedra | Cambia de qué está hecho |

*Toma con croma* detecta el color del plató, recorta a la persona y la pone delante de la escena en 3D o de otra
imagen. Si no hay plató, la recorta la IA del equipo. Todo queda en la red de nodos, para afinarlo a mano.

```sh
ffusion-cli trae heroe.glb -o escena.ffp
ffusion-cli efecto "que se desintegre" --desde 24 --proyecto escena.ffp
ffusion-cli croma toma.mp4 --fondo ciudad.jpg -o compuesta.ffp
```

**Con Claude Code.** `ffusion-cli mcp CARPETA` es un servidor MCP. En la carpeta donde están los archivos:

```sh
claude mcp add fracture-fusion -- ffusion-cli mcp .
```

Después se le habla normal: «coge heroe.glb y que arda a partir del segundo dos», «pon toma.mp4 sobre una calle de
noche y expórtalo en vídeo». Claude importa, pone el efecto, mira el resultado y lo corrige; puede usar cualquier nodo
del programa, menos los de código Python. Solo toca archivos de esa carpeta. En `skills/estudio-3d` hay una guía para que
lo haga mejor: se copia a `~/.claude/skills`.

## Guardar la película

*Guardar la película* en el panel «Estudio», o `ffusion-cli film`, hace el vídeo con luz realista, sus voces y su sonido, y
si se quiere, los subtítulos en un archivo `.srt`. Hay tres calidades: `borrador`, para ver si la escena
funciona; `normal`, y `cine`, con más detalle en luces y sombras. La cámara, el
sol y la luz se ponen en el nodo «Escena».

Cada fotograma se guarda en una carpeta junto al vídeo, así que se puede parar cuando se quiera: al
repetir la orden solo se hacen los que faltan o los que han cambiado. Con `--part 1/3`, `2/3` y `3/3`, tres
ordenadores que comparten la carpeta hacen un tercio cada uno; al final, la misma orden sin `--part` lo junta todo.

Una habitación amueblada con una persona que se mueve, a 1280x720 y sin tarjeta gráfica, tardó unos 4 segundos por fotograma
en `borrador`, entre 7 y 11 en `normal` y unos 20 en `cine`, en un equipo de 4 núcleos ocupado a medias con otras cosas.
El primer fotograma de cada plano tarda unas tres veces más. En `normal` usa unos 2 GB de memoria y, en disco, 1,5 MB por fotograma.

La vista 3D muestra las fotografías de 360° de forma aproximada, sin las sombras que dan. El render con
tarjeta gráfica todavía no las admite, ni tampoco la piel, el pelo o los recortes: esas escenas las hace el procesador.

## Texturas

«Material» lleva las imágenes y «Proyectar textura» decide cómo se colocan. Se proyectan antes de
romper o animar el objeto: desde ahí acompañan a cada trozo.

## En un equipo modesto

En el render final (`F12`), deja marcado *Limpiar con IA* y baja las muestras a 8. Con las mismas
muestras, el error frente a la imagen final baja entre un 15 y un 30 % respecto a la limpieza sencilla
de antes, medido en dos ejemplos. Añade unos segundos por imagen.

![4 muestras: sin limpiar y limpiada con IA](docs/images/ia-render.jpg)

## IA

Los modelos son de pesos abiertos, van con el programa (22 MB) y se calculan en el procesador. No se
envía nada a ningún sitio. Sus autores y licencias están en [`ia/LICENCIAS.txt`](ia/LICENCIAS.txt).

| Nodo | Para qué |
|---|---|
| Quitar fondo (IA) | Recorta el objeto o la persona principal, o entrega su máscara |
| Profundidad (IA) | Da distancia a una foto, para ponerle niebla, cambiar el foco o componer dentro de ella |
| Foto a relieve 3D | Convierte en malla con color una imagen con distancia, para mover un poco la cámara |
| Ampliar (IA) | Agranda 2 o 4 veces con los bordes nítidos |

![Una foto: con el fondo quitado, su profundidad, con niebla y en relieve](docs/images/ia-fotos.jpg)

## Pintar

Añade «Pintar» detrás del objeto y arrastra sobre él en la vista 3D. Se puede pintar color, relieve
o una máscara, que otros nodos usan para actuar solo ahí.

## Componer imágenes

«Renderizar escena» convierte la escena en una imagen, y los nodos de *Composición* la retocan. Los
que tienen una entrada «Máscara» solo actúan donde la máscara es clara. Con *Fondo transparente* se
puede poner otro cielo detrás, y «Enfoque por distancia» cambia el foco sin repetir el render.
Mientras se trabaja conviene un tamaño pequeño y pocas muestras; se suben para la imagen final.

**Vídeo.** «Leer imagen» abre también un vídeo, un fotograma cada vez. Para guardar el resultado como vídeo, usa
*Archivo → Exportar la animación…* o el botón *Animación…* del render final, y elige AVI o MP4.

**Recorte a mano.** Con el nodo seleccionado, sus puntos se arrastran sobre la imagen. Doble clic añade
uno, o quita el que esté debajo. Para ver lo que queda fuera, muestra el nodo anterior con su ojo. Con *Cambia con el tiempo*, la forma se guarda en el fotograma actual.

**Seguir un punto.** En el fotograma 1, arrastra el punto hasta algo con contraste y reproduce. Después,
elige si se mueve otra imagen con él o si el vídeo se queda quieto. Con dos puntos sigue también el giro y el tamaño.

**Seguir la cámara.** «Seguir cámara» averigua cómo se movía la cámara de un vídeo. Conéctalo a la segunda
entrada de «Escena», junto con tus objetos; quita el suelo, usa *Fondo transparente* en «Renderizar escena» y
ponlo encima del vídeo con «Componer». Los puntos que dibuja muestran dónde está cada cosa.

![Una bola dorada añadida a un vídeo en el que la cámara gira](docs/images/camara.jpg)

## Personajes

«Importar personaje» lee un GLTF o un FBX y lo reproduce con la línea de tiempo. Para mover una malla
propia: una «Curva» por puntos es la cadena de huesos; «Girar hueso» y «Llevar huesos a un lugar» la mueven,
y «Mover con huesos» hace que la malla la siga. Una curva que empieza en el punto de otra se mueve con ella.
*Archivo → Ejemplos → Baile* es un caso completo.

### Personas que actúan

«Persona» da una persona vestida sin modelar nada: se elige sexo, edad, peso, altura, ascendencia, peinado y
ropa, y cada número de «Cara» es alguien distinto. Lo que hace se escribe, un renglón por orden, con el segundo
en que ocurre:

```
0 de pie
1 anda 1,5 0 3
4 mira 0 1,6 5
4,5 saluda
6 alegre 0,8
7 sentado
```

Anda y corre pisando de verdad, respira y parpadea sola, y si le conectas una «Voz» mueve los labios con ella.
Con «anda» se pueden dar varios puntos seguidos (`1 anda 1 0 0 1 0 2`) para rodear una mesa, y las manos se
apartan solas del cuerpo y de la ropa. En las películas hechas con guion, cada persona busca el camino entre los
muebles y se vuelve hacia quien le habla.
Los cuerpos, la ropa y el pelo son de la comunidad de MakeHuman, en dominio público:
[`personas/LICENCIAS.txt`](personas/LICENCIAS.txt).

## Voces y sonido

El nodo «Voz» dice en español lo que se escribe y mueve los labios a la vez. Hay diez voces y se calculan en
el procesador, sin internet; antes hay que descargarlas una vez (unos 115 MB). También sirve una grabación propia: si
además se escribe lo que dice, los labios encajan mejor. «Sonido» añade música o efectos. Los vídeos salen
con su banda sonora:

```sh
ffusion-cli film pelicula.ffp -o pelicula.mp4 --subtitles
```


## Expresiones

El nodo «Expresión» repite un código corto en cada punto o cara. `@` da acceso a sus valores:

```c
@P.y += a * sin(@P.x * 4 + @Time * 2);
@color = lerp({0.1, 0.3, 0.8}, {1, 1, 1}, fit(@P.y, 0, 1, 0, 1));
```

## Python

Hace falta Python 3.8 o posterior. El programa lo busca en el `PATH`; con la variable
`FF_PYTHON` se elige otro. NumPy es opcional.

**Nodo Python.** `geo` es la geometría de la primera entrada:

```python
for i, (x, y, z) in enumerate(geo.points):
    geo.points[i] = (x, y + a * z, z)
geo.point["peso"] = [y for x, y, z in geo.points]   # atributo por punto
n = geo.add_point((0, 3, 0))
geo.add_face([0, 1, n])
```

También están `geo.prim`, `geo.detail`, `geo.faces`, `inputs`, `frame`, `time`, `fps` y los valores `a`, `b` y `c`.

**Nodos propios.** Un archivo `.py` en la carpeta de extensiones (menú *Python*) añade un nodo
con sus controles. [`extensions/torcer.py`](extensions/torcer.py) es un ejemplo completo.

**Proyectos desde un programa,** con [`python/ffusion.py`](python/ffusion.py):

```python
import ffusion
p = ffusion.Project()
caja = p.add("box", size=(2, 2, 2))
p.add("voronoi_fracture", caja, pieces=40)
p.render("caja.png", final=True)
```

El código Python de un proyecto puede hacer en el equipo lo mismo que cualquier programa. Por eso
se pregunta antes de ejecutar el de un proyecto ajeno; en la línea de comandos hace falta `--allow-scripts`.

## Compilar

**Ubuntu 24.04**

```sh
sudo apt install cmake g++ qt6-base-dev libgl-dev libvulkan-dev glslang-tools \
  libtbb-dev libeigen3-dev nlohmann-json3-dev catch2 libstb-dev
cmake --preset linux && cmake --build --preset linux -j
./build/bin/fracture-fusion
```

**Windows** (Visual Studio 2022, [vcpkg](https://vcpkg.io) y Qt 6.4 o posterior)

```bat
set VCPKG_ROOT=C:\ruta\a\vcpkg
set CMAKE_PREFIX_PATH=C:\Qt\6.8.2\msvc2022_64
cmake --preset windows
cmake --build --preset windows
cmake --install build --config Release --prefix dist
C:\Qt\6.8.2\msvc2022_64\bin\windeployqt dist\fracture-fusion.exe
```

Al configurar se descargan [Jolt Physics](https://github.com/jrouwe/JoltPhysics), para los cuerpos rígidos, y
[Manifold](https://github.com/elalish/manifold), para combinar formas, [ufbx](https://github.com/ufbx/ufbx), para leer FBX, y
[TinyEXR](https://github.com/syoyo/tinyexr), para las imágenes EXR, y [miniaudio](https://github.com/mackron/miniaudio), para el sonido. La letra de los textos es DejaVu Sans
([licencia](engine/fonts/LICENSE-DejaVu.txt)).
Cada pull request genera además un `.zip` para Windows en la pestaña *Actions*.

**Pruebas:** `ctest --preset linux`. Las de dibujo se omiten si no hay Vulkan;
con `FF_REQUIRE_VULKAN=1` fallan en lugar de omitirse. `FF_REQUIRE_PYTHON=1` hace lo mismo con Python.

## Estructura

| Carpeta | Contenido |
|---|---|
| `engine/` | Geometría, nodos, simulaciones, caché, proyectos y Python. Sin Qt ni Vulkan. |
| `render/` | Vista 3D con Vulkan y render final. |
| `app/` | Aplicación Qt. |
| `cli/` | Línea de comandos. |
| `tests/` | Pruebas. |
| `extensions/`, `python/` | Ejemplo de nodo en Python y módulo `ffusion`. |
| `ia/`, `personas/`, `tools/` | Modelos de IA, cuerpos y ropa, y los programas que los preparan. |
| `docs/superpowers/` | Diseño y plan. |

### Añadir un nodo

Se registra en `engine/src/nodes/` y se da de alta en `builtin.cpp`. La ventana
crea sus controles sola, a partir de la descripción de cada valor:

```cpp
registry.add({.id = "flatten", .label = "Aplanar", .category = category::modify,
              .description = "Aplasta la geometría contra el suelo.",
              .inputs = {{"Geometría"}},
              .params = {ParamSpec::real("amount", "Cantidad", 1.0, 0.0, 1.0)},
              .cook = [](CookContext& c) {
                  Geometry g = c.input(0);  // copia barata: los datos se comparten
                  const float keep = 1 - float(c.getFloat("amount"));
                  for (Vec3& p : g.editPositions()) p.y() *= keep;
                  return g;
              }});
```
