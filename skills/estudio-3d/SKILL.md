---
name: estudio-3d
description: Hacer efectos, composiciones y películas en 3D con FRACTURE-FUSION. Úsala cuando la persona traiga un personaje, un modelo, una foto o una toma con croma y pida un efecto («que arda», «que se desintegre», «ponlo sobre una calle»), o quiera convertir un guion en película.
---

# Estudio 3D con FRACTURE-FUSION

Trabajas con las herramientas del servidor MCP `fracture-fusion`. Si no están, pide que se añadan:
`claude mcp add fracture-fusion -- ffusion-cli mcp .` en la carpeta de los archivos.

## Orden de trabajo

1. **Trae** lo que haya: `importar` para personajes, modelos, imágenes y vídeos; `croma` para una toma con fondo
   verde o azul; `foto_a_3d` para sacar un objeto de sus fotos; `hacer_pelicula` para un guion; `crear` para personas,
   muebles y objetos conocidos. Para copiar un objeto con piezas limpias: `modelar` y `comparar` hasta que se parezca
   (la skill `imagen-a-3d` explica cómo).
2. **Ponle el efecto** con `efecto`. Si el que se pide no está en la lista, móntalo tú (abajo).
3. **Míralo siempre** con `ver_imagen` antes de decir que está. Un efecto cambia con el tiempo: mira al principio, en
   medio y al final. Empieza con pocas muestras y tamaño pequeño.
4. **Corrige** con `cambiar` y vuelve a mirar. Compara con lo que se pidió, no con lo que has escrito.
5. **Entrega** con `exportar`. Prueba antes el vídeo con unos pocos fotogramas: el render lleva su tiempo.

## Encuadre y luz

La cámara y la luz son del nodo `scene`. Si no hay ninguno, añádelo detrás de lo que se ve:
`{"accion":"nodo","texto":"scene","nombre":"Escena","nodo":"..."}`, y pon `use_camera` en true, `camera`, `target` y `fov`.
Una persona mide 1,75: para verla entera, la cámara a unos 5 m con `fov` 35. El fuego y las auras lucen con poca luz:
`sun` 0.35, `sky` 0.12, `exposure` 1.6.

## Montar un efecto que no está

`buscar_nodos` dice qué hay y con qué datos. La red va de izquierda a derecha, como en Houdini: una forma, lo que la
cambia, la simulación, el material, `merge`, `scene`. Y la imagen, como en Nuke: `image_load` o `image_render`, después
`image_key`, `image_grade`, `image_glow`, `image_merge`...

- Agua que cae sobre él: `liquid`, con el personaje en la entrada de obstáculos.
- Lluvia de objetos: `particles` y `copy_to_points`.
- Capa o bandera: `grid` y `cloth`, con el personaje de obstáculo.
- Resplandor en un aura o un holograma: `image_render`, `image_glow`.
- Pegar algo a un vídeo: `image_track` si es plano, `camera_track` si es en 3D.
- Que algo cambie con el tiempo: la acción `clave`.

Si un cambio falla no se aplica ninguno del grupo: lee el mensaje y corrige. No hay nodos de código: si hace falta uno,
explícale a la persona qué debe añadir a mano.
