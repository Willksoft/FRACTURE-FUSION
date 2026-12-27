# FRACTURE-FUSION

Programa de escritorio para romper objetos 3D mediante nodos. Cada nodo hace una
operación (crear, deformar, fracturar, separar) y el resultado se actualiza al
cambiar cualquier valor. Motor, renderizador e interfaz propios, en C++20, Qt 6 y Vulkan.

![Un muro fracturado por un impacto, con su red de nodos](docs/images/ventana.png)

## Estado

Primera versión. Fractura un objeto de principio a fin:

- **Crear:** caja, esfera, rejilla y dispersión de puntos.
- **Modificar:** transformar y ruido.
- **Destruir:** fractura Voronoi y separar piezas.
- **Organizar y archivos:** unir, importar y exportar OBJ.
- Vista de cualquier nodo intermedio, deshacer, guardar y abrir proyectos.

Aún no tiene línea de tiempo, física, partículas, humo, materiales ni render final.

## Uso

| Acción | Cómo |
|---|---|
| Añadir un nodo | `Tab` o botón derecho en el editor |
| Conectar | Arrastrar de un círculo a otro |
| Desconectar | Soltar el cable en el vacío |
| Ver un nodo en 3D | Su icono de ojo, doble clic o `V` |
| Girar, desplazar y acercar la vista | Arrastrar, botón central, rueda |
| Encuadrar | `F` |
| Exportar | `Ctrl+E` |

En *Archivo → Ejemplos* hay tres proyectos para empezar.

También funciona sin ventana:

```sh
ffusion-cli info examples/muro-impacto.ffp
ffusion-cli export examples/cubo-roto.ffp --set fractura.pieces=200 -o piezas.obj
ffusion-cli render examples/roca.ffp -o roca.png --size 1920x1080
```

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

Cada pull request genera además un `.zip` para Windows en la pestaña *Actions*.

**Pruebas:** `ctest --preset linux`. Las de dibujo se omiten si no hay Vulkan;
con `FF_REQUIRE_VULKAN=1` fallan en lugar de omitirse.

## Estructura

| Carpeta | Contenido |
|---|---|
| `engine/` | Geometría, atributos, nodos, caché y proyectos. Sin Qt ni Vulkan. |
| `render/` | Renderizador Vulkan, en ventana o en imagen. |
| `app/` | Aplicación Qt. |
| `cli/` | Línea de comandos. |
| `tests/` | Pruebas. |
| `docs/superpowers/` | Diseño y plan de esta versión. |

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
