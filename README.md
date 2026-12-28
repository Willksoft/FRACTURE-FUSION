# FRACTURE-FUSION

Programa de escritorio para crear y destruir objetos 3D mediante nodos: fracturas,
derrumbes, partículas, humo, fuego y agua. Cada nodo hace una operación y el resultado
se actualiza al cambiar cualquier valor. Motor, renderizador e interfaz propios, en
C++20, Qt 6 y Vulkan.

![Un muro fracturado por un impacto, con su red de nodos](docs/images/ventana.png)

![Una hoguera, agua y una escalera hecha con Python, en el render final](docs/images/render.jpg)

## Qué hace

- **Crear y modificar:** caja, esfera, rejilla, dispersión de puntos, copias, transformar y ruido.
- **Destruir:** fractura Voronoi y separar piezas.
- **Simular:** cuerpos rígidos, partículas, humo y fuego, y líquidos.
- **Animar:** línea de tiempo y fotogramas clave en cualquier valor numérico.
- **Aspecto:** materiales (metal, vidrio, luz propia), sol, cielo y cámara.
- **Render final:** trazado de caminos con el procesador, imagen a imagen o animación.
- **Python:** nodo con código, nodos propios en archivos `.py` y proyectos desde un programa.
- **Archivos:** importar y exportar OBJ, también como secuencia.

Limitaciones actuales:

- Las simulaciones y el render final usan el procesador, no la tarjeta gráfica.
- Los nodos no se influyen entre sí al simular: el agua no empuja las piezas ni el fuego las quema.
- No hay texturas ni imágenes, y solo se intercambian archivos OBJ (ni USD, ni Alembic, ni VDB).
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

Al configurar se descarga [Jolt Physics](https://github.com/jrouwe/JoltPhysics), el motor de cuerpos rígidos.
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
