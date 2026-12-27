# FRACTURE-FUSION, primera versión: plan de implementación

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Aplicación nativa de nodos que fractura un objeto de principio a fin y lo muestra mientras se cambian los valores.

**Architecture:** Tres capas: `engine/` (geometría, nodos, caché, proyectos; sin Qt ni Vulkan), `render/` (Vulkan, con o sin ventana) y dos ejecutables que las usan: `app/` (Qt 6) y `cli/`. El grafo es un valor copiable: deshacer guarda copias y el cálculo trabaja en otro hilo sobre una instantánea.

**Tech Stack:** C++20, CMake ≥ 3.24, Qt ≥ 6.4, Vulkan 1.1 (cargado en tiempo de ejecución), Eigen 3.4, oneTBB, nlohmann-json, Catch2 v3, GLSL.

**Spec:** `docs/superpowers/specs/2026-12-27-primera-version-design.md`

## Global Constraints

- `engine/` no incluye cabeceras de Qt ni de Vulkan.
- Ningún nodo modifica la geometría que recibe.
- Misma semilla, mismo resultado, con cualquier número de hilos. Nada de `std::*_distribution`: su resultado cambia entre compiladores.
- Interfaz, mensajes y documentación en español; identificadores en inglés.
- Eje vertical: Y. Caras en sentido antihorario vistas desde fuera.
- Linux (GCC 13) y Windows (MSVC 2022).

## Review Focus

1. OBJ inexistente, vacío o corrupto → nodo en rojo con el motivo; la aplicación sigue. (Task 3)
2. Fracturar una malla abierta → piezas sin tapas y aviso visible. (Task 4)
3. Pedir miles de piezas mientras se arrastra un valor → la ventana responde y el cálculo se cancela. (Tasks 2 y 7)
4. Conectar en círculo o borrar un nodo intermedio → el grafo sigue siendo válido y deshacer lo restaura. (Tasks 2 y 5)
5. Proyecto dañado o de una versión futura → mensaje claro; no se pierde el proyecto abierto. (Task 5)
6. Equipo sin Vulkan → la aplicación abre y explica el problema. (Task 7)

---

### Task 1: Geometría y atributos

**Files:** Create `CMakeLists.txt`, `engine/CMakeLists.txt`, `engine/include/ff/{math,attributes,geometry,mesh_ops}.h`, `engine/src/{attributes,geometry,mesh_ops}.cpp`, `tests/{CMakeLists.txt,test_geometry.cpp}`

**Interfaces — Produces:**
- `ff::Vec3` = `Eigen::Vector3f`, `ff::Vec3d`, `ff::Mat4`, `ff::Bounds`
- `AttributeTable`: `size()`, `resize(n)`, `find<T>(name) -> const std::vector<T>*`, `edit<T>(name, T def) -> std::vector<T>&` (copia al escribir), `append(other)`, `gather(indices)`; `T` ∈ `float`, `Vec3`, `int32_t`
- `Geometry`: `points`, `prims`, `detail` (`AttributeTable`), `positions()`, `editPositions()`, `prim(i) -> span<const int32_t>`, `setTopology(starts, verts)`, `byteSize()`
- `mesh_ops.h`: `triangulate(const Geometry&) -> TriMesh{points, tris, sourcePrim}`, `isClosed`, `signedVolume`, `pointNormals`, `connectedPieces`

- [ ] Pruebas: copiar una geometría y editar la copia no cambia el original; `append` rellena con el valor por defecto los atributos que faltan; una caja da `isClosed == true` y volumen 1; quitarle una cara da `false`.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R geometry`
- [ ] Commit

### Task 2: Grafo, registro de nodos y cálculo

**Files:** Create `engine/include/ff/{node_type,graph,cooker}.h`, `engine/src/{node_type,graph,cooker}.cpp`, `tests/test_graph.cpp`, `tests/test_cooker.cpp`

**Interfaces — Produces:**
- `ParamValue` = `variant<bool, int, double, Vec3, string>`; `ParamSpec`, `InputSpec`, `NodeType{id, label, category, inputs, variadic, params, cook, externalKey}`; `Registry::builtin()`
- `CookContext`: `input(i)`, `inputCount()`, `getInt/getFloat/getBool/getVec3/getString(name)`, `warn(text)`, `checkCancelled()`; errores con `CookError`
- `Graph` (valor copiable): `addNode(type, x, y) -> NodeId`, `removeNode`, `connect(from, to, slot) -> bool` (rechaza ciclos), `disconnect(to, slot)`, `setParam` (valida tipo y límites), `displayNode`
- `Cooker(registry, cacheBytes)::cook(graph, node, baseDir, stop_token) -> CookResult{geometry, reports, cancelled}`

- [ ] Pruebas: un ciclo se rechaza y no cambia nada; borrar un nodo intermedio desconecta a sus vecinos; cambiar un valor solo recalcula ese nodo y los siguientes (contador de ejecuciones); un error llega como informe del nodo culpable; volver a un valor anterior sale de la caché; cancelar devuelve `cancelled`; la caché no supera su límite.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R "graph|cooker"`
- [ ] Commit

### Task 3: Nodos básicos y OBJ

**Files:** Create `engine/src/nodes/{primitives,transform,noise,scatter,explode,merge,obj}.cpp`, `engine/{include/ff,src}/{obj_io,noise,random,inside}.*`, `tests/test_nodes.cpp`, `tests/test_obj.cpp`

**Interfaces — Produces:** tipos `box`, `sphere`, `grid`, `import_obj`, `transform`, `noise`, `scatter`, `explode`, `merge`, `export_obj`; `loadObj(path, ObjOptions) -> Geometry`, `saveObj(geometry, path)`; `InsideTester(TriMesh)::contains(p)`

- [ ] Pruebas: caja y esfera cerradas con el volumen esperado; el ruido con amplitud 0 no mueve nada y con la misma semilla repite; los puntos dispersados en volumen caen dentro; unir dos objetos fracturados no mezcla números de pieza; OBJ de ida y vuelta conserva la malla; índices fuera de rango, archivo vacío o inexistente dan `CookError` con número de línea o ruta.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R "nodes|obj"`
- [ ] Commit

### Task 4: Fractura Voronoi

**Files:** Create `engine/include/ff/{clip,polygon,voronoi}.h`, `engine/src/{clip,polygon,voronoi}.cpp`, `engine/src/nodes/fracture.cpp`, `tests/test_fracture.cpp`

**Interfaces — Produces:**
- `triangulateLoops(points2d, loops) -> tris`: usa siempre todos los vértices, para no abrir la malla
- `clip(const ClipMesh&, Plane, bool cap) -> ClipMesh`
- `voronoiFracture(const Geometry&, span<const Vec3> sites, FractureOptions, stop_token) -> Geometry` con `piece` (puntos y caras) e `inside` (caras)
- tipo de nodo `voronoi_fracture`: `pieces` = 30, `seed` = 1, `split_islands` = sí; entrada 2 opcional con puntos

**Algoritmo:** por cada celda, vecinos ordenados por distancia; se recorta con cada plano mediador y se para cuando `distancia / 2` supera el radio de la pieza. Cada punto está dentro (`s <= 0`) o fuera, nunca «encima»; los cortes comparten vértice por arista, así que forman lazos cerrados que se tapan.

- [ ] Pruebas, sobre caja, esfera, esfera con ruido, toro y dos cajas unidas, con 1, 2, 10 y 100 piezas: cada pieza cerrada, volumen positivo y suma de volúmenes igual al original (tolerancia relativa 1e-4). Planos que pasan justo por vértices o caras. Puntos de corte repetidos. Mismo resultado con 1 y 4 hilos. Malla abierta → aviso y piezas sin tapas.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R fracture`
- [ ] Commit

### Task 5: Documento, deshacer y proyectos

**Files:** Create `engine/include/ff/{document,project_io}.h`, `engine/src/{document,project_io}.cpp`, `tests/test_document.cpp`

**Interfaces — Produces:**
- `Document`: `graph()`, `edit(label, fn, mergeKey = "")`, `undo()`, `redo()`, `isModified()`, `markSaved()`
- `saveProject(graph, path)` (escribe en temporal y renombra), `loadProject(path) -> LoadedProject{graph, warnings}`; `ProjectError`

- [ ] Pruebas: arrastrar un valor es un solo paso al deshacer; deshacer un borrado restaura conexiones; guardar y abrir da el mismo grafo y el mismo resultado; JSON dañado, versión 999, tipo desconocido o ciclo dan `ProjectError`.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R document`
- [ ] Commit

### Task 6: Renderizador Vulkan y línea de comandos

**Files:** Create `render/{CMakeLists.txt,include/ff/render/*,src/*,shaders/*}`, `cli/main.cpp`, `examples/*.ffp`, `tests/{test_render.cpp,test_cli.cmake}`

**Interfaces — Produces:**
- `buildRenderMesh(const Geometry&, RenderMeshOptions) -> RenderMesh{triangles, lines, points, bounds}` (CPU)
- `OrbitCamera`: `orbit`, `pan`, `dolly`, `frame(Bounds)`, `view()`, `projection(aspect)`
- `SceneRenderer(VulkanContext, VkRenderPass, samples)`: `setMesh`, `record(cmd, extent, camera, options)`
- `renderOffscreen(const RenderMesh&, camera, w, h, options) -> Image`
- `ffusion-cli nodes | info | export | render`, con `--node`, `--set nodo.valor=x`, `-o`, `--size`

- [ ] Pruebas: el centro de la imagen de una esfera no es fondo y las esquinas sí; cero mensajes de las capas de validación; la línea de comandos exporta un OBJ con las piezas pedidas y devuelve un código distinto de 0 ante un error.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R "render|cli"`
- [ ] Commit

### Task 7: Aplicación Qt

**Files:** Create `app/{CMakeLists.txt,main.cpp,main_window.*,cook_controller.*,node_scene.*,node_items.*,node_palette.*,properties_panel.*,viewport.*,theme.*}`, `tests/test_app.cpp`

**Interfaces:** Consumes `Document`, `Cooker`, `SceneRenderer`, `buildRenderMesh`. `CookController::request(graph, node, baseDir)` emite `finished(CookOutput)`; siempre atiende la última petición y cancela la anterior si lleva más de 400 ms.

- [ ] Pruebas con `QT_QPA_PLATFORM=offscreen`: arrastrar de una salida a una entrada conecta; mover un control cambia el grafo y se deshace en un paso; un error pinta el nodo y muestra el motivo; sin Vulkan aparece la explicación y el resto funciona; cerrar con cambios pregunta.
- [ ] Ver que fallan, implementar, ver que pasan: `ctest --test-dir build -R app`
- [ ] Abrir la aplicación en Xvfb con Vulkan por software, usarla y revisar las capturas.
- [ ] Commit

### Task 8: Windows, integración continua y documentación

**Files:** Create `.github/workflows/build.yml`, `vcpkg.json`, `CMakePresets.json`, `.gitignore`; Modify `README.md`

- [ ] Linux: compilar y pasar todas las pruebas. Windows: compilar, pasar las del motor y publicar un `.zip` listo para abrir.
- [ ] README: qué es, cómo compilar, cómo usarlo, estructura y cómo añadir un nodo.
- [ ] Commit, subir la rama y abrir el pull request en borrador.
