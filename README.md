# FRACTURE-FUSION

Programa de escritorio para crear, romper, simular y retocar escenas 3D mediante nodos. Cada
nodo hace una operación y el resultado se actualiza al cambiar cualquier valor. Motor,
renderizador e interfaz propios, en C++20, Qt 6 y Vulkan. Pensado para equipos modestos.

![Un muro fracturado por un impacto, con su red de nodos](docs/images/ventana.png)

![Una hoguera, agua y una escalera hecha con Python, en el render final](docs/images/render.jpg)

![Un muro de ladrillo con textura que se rompe](docs/images/texturas.jpg)

![Render retocado con nodos de composición](docs/images/composicion.jpg)

## Qué hace

- **Modelar:** formas básicas, extruir, doblar, subdividir, remallar, reducir, repetir, reflejar, ruido y combinar formas (unir, restar, intersecar).
- **Terrenos y plantas:** terreno con erosión, curvas, barrido, hierba, pelo y árboles.
- **Destruir:** fractura Voronoi y separar piezas.
- **Simular:** cuerpos rígidos, telas, cuerpos blandos, partículas, humo y fuego, y líquidos en los que flotan los objetos.
- **Animar:** línea de tiempo y fotogramas clave en cualquier valor numérico.
- **Aspecto:** materiales (metal, vidrio, luz propia), texturas de color, rugosidad y relieve, sol, cielo y cámara.
- **Render final:** trazado de caminos con el procesador, imagen a imagen o animación.
- **Componer imágenes:** renders con opacidad y distancia, mezclas, máscaras, corrección de color, desenfoque, resplandor, enfoque y niebla por distancia, quitar fondos de color, texto y secuencias.
- **Programar:** nodo de expresiones, rápido y sin permisos; nodo con código Python, nodos propios en archivos `.py` y proyectos desde un programa.
- **Archivos:** lee OBJ, STL, PLY, GLB y GLTF; guarda OBJ, STL, PLY y GLB, también como secuencia. Imágenes en PNG, JPG y HDR.

Limitaciones actuales:

- Las simulaciones, el render final y la composición usan el procesador, no la tarjeta gráfica.
- No hay personajes: ni esqueletos, ni pieles, ni animación de archivos GLTF.
- No lee ni guarda FBX, USD, Alembic, VDB ni EXR.
- No hay mapas de normales, y el relieve no se guarda en GLB.
- La composición no tiene seguimiento de vídeo ni recorte a mano; las máscaras son formas, colores o capas.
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
```

## Texturas

«Material» lleva las imágenes y «Proyectar textura» decide cómo se colocan. Se proyectan antes de
romper o animar el objeto: desde ahí acompañan a cada trozo.

## Componer imágenes

«Renderizar escena» convierte la escena en una imagen, y los nodos de *Composición* la retocan. Los
que tienen una entrada «Máscara» solo actúan donde la máscara es clara. Con *Fondo transparente* se
puede poner otro cielo detrás, y «Enfoque por distancia» cambia el foco sin repetir el render.
Mientras se trabaja conviene un tamaño pequeño y pocas muestras; se suben para la imagen final.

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
[Manifold](https://github.com/elalish/manifold), para combinar formas. La letra de los textos es DejaVu Sans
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
