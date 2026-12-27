# FRACTURE-FUSION — Diseño de la primera versión

**Estado:** aprobado el 27-12-2026.

## Intención

Un software propio de creación 3D procedural, al estilo de Houdini, sin Blender
ni Houdini por debajo. Es nativo (C++20, Qt 6, Vulkan), basado en nodos desde el
principio y utilizable en ordenadores modestos.

La primera versión demuestra el camino completo con un caso real: **fracturar un
objeto de principio a fin** y ver el resultado mientras se cambian los valores.

*Supuesto mío, sin confirmar:* que la destrucción es el uso principal. Lo deduzco
del nombre del proyecto; si no lo es, cambia el orden de las fases siguientes,
no esta versión.

## Objetivos

- Conectar nodos, mover un valor y ver cómo se actualiza el viewport.
- Ver el resultado de cualquier nodo intermedio.
- Nodos: caja, esfera, rejilla, importar OBJ, transformar, ruido, dispersar
  puntos, fractura Voronoi, separar piezas, unir y exportar OBJ.
- Guardar, abrir, deshacer y rehacer.
- Usar el motor también desde la línea de comandos.
- Linux y Windows.

## Fuera de esta versión

Línea de tiempo, física, partículas, humo, fluidos, tela, materiales, render
final, Python, plugins, OpenUSD, y explorador de escenas o de recursos.

## Lo que sería un fracaso aunque funcione

- Un editor 3D genérico con los nodos añadidos después.
- Que la ventana se congele mientras se calcula.
- Piezas con agujeros: la física posterior necesita sólidos cerrados.

## Reglas

1. Ningún nodo modifica la geometría que recibe.
2. Solo se recalcula lo que cambia y lo que depende de ello.
3. La misma semilla da siempre el mismo resultado, con cualquier número de hilos.
4. Los datos viajan como atributos de puntos, caras u objeto desde el primer día.
5. El motor no depende de Qt ni de Vulkan.

## Enfoques considerados

| Enfoque | A favor | En contra |
|---|---|---|
| **Rebanada vertical** (elegido) | Prueba pronto la arquitectura completa; siempre hay algo que usar | Cada parte empieza siendo pequeña |
| Fase a fase según la tabla original | Sigue la tabla al pie de la letra | Interfaz y viewport primero lleva al editor genérico que se quería evitar |
| Solo motor y después interfaz | Motor muy sólido | Mucho tiempo sin nada que ver ni probar |

## Decisiones técnicas

Decididas en la petición: C++20, Qt 6, Vulkan, CMake, Eigen y oneTBB.

Decisiones mías:

- **Sin OpenCL.** El cálculo en GPU irá con Vulkan compute cuando haga falta.
- **Sin Rust en el núcleo.** Se puede combinar con C++, pero Qt, PhysX, OpenVDB
  y Embree son C++ y mantener dos lenguajes en el motor costaría más de lo que
  aporta. Queda como opción para plugins, a través de una interfaz en C.
- **PhysX, OpenVDB, Embree y OpenUSD** entran en la fase que los use.
- **Fractura propia:** se recorta la malla cerrada con los planos de cada celda
  de Voronoi y se tapa cada corte. Trabaja en doble precisión y clasifica cada
  punto solo como dentro o fuera, de modo que los cortes siempre cierran.
- **Mallas abiertas:** se cortan sin tapas y el nodo lo avisa.
- **Cálculo en segundo plano** y cancelable. La caché tiene un límite de memoria.
- **Vulkan se carga en tiempo de ejecución.** Si falta, la aplicación abre y
  explica el problema en lugar de no arrancar.
- **Un solo renderizador** para la ventana y para imágenes sin ventana, lo que
  permite probarlo automáticamente.
- **Proyectos en JSON** (`.ffp`), con número de versión.
- **Interfaz y documentación en español;** identificadores del código en inglés.

## Cómo se comprueba

- La suma de volúmenes de las piezas es igual al volumen original.
- Cada pieza es un sólido cerrado.
- Mismo resultado al repetir y al cambiar el número de hilos.
- Un cambio solo recalcula los nodos afectados.
- Imágenes de prueba con Vulkan por software y capas de validación sin errores.
- La velocidad en GPU real queda por medir en un equipo con tarjeta gráfica.

## Fases siguientes

Cada una con su propio diseño: línea de tiempo y cuerpos rígidos → partículas →
humo, fuego y fluidos → materiales y render → Python y extensiones.
