# Simulación, render y Python: diseño

Completa las fases que quedaban tras la primera versión. Se mantienen sus reglas: el motor no conoce
Qt ni Vulkan, los nodos no modifican sus entradas y la misma semilla da el mismo resultado.

## Tiempo y simulación

- El fotograma forma parte de la petición de cálculo. Los nodos que no dependen del tiempo se calculan una vez.
- Una simulación avanza de uno en uno y guarda lo necesario para volver a cualquier fotograma ya calculado.
- **Cuerpos rígidos:** Jolt Physics en modo determinista. Es la única pieza ajena; escribir un motor propio
  de contactos no aportaba nada al programa.
- **Humo, fuego y líquidos:** rejilla propia con la presión resuelta por multimalla. El líquido usa FLIP.

## Render final

- Trazado de caminos con el procesador: funciona en equipos sin una tarjeta con trazado de rayos.
- Materiales y escena viajan como atributos de la geometría, así que los conservan copias, uniones y fracturas.
- El sol y las caras con luz propia se muestrean directamente. Las llamas solo se encuentran al azar, por eso
  una escena iluminada solo por fuego necesita más muestras.
- El grano se limpia guiándose por color, forma, distancia y ruido medido en cada píxel.

## Python

- El intérprete es un proceso aparte. Si el código falla o no acaba, se termina sin afectar al programa, y no
  hay que compilar para una versión concreta de Python.
- El permiso para ejecutar código es una propiedad del grafo que no se guarda. Va con cada copia, de modo que
  un cálculo en marcha de un proyecto sin permiso nunca lo adquiere al abrir otro.
- Se recuerda por la huella SHA-256 del código permitido o escrito en el equipo.
- Las extensiones no piden permiso: las instala quien usa el programa.
