---
name: imagen-a-3d
description: Use when recreating something seen in an image (photo, drawing, blueprint, concept sheet) as a 3D object with FRACTURE-FUSION, or when a model "no se parece", "le falta fidelidad" or "parece de juguete" next to its reference.
---

# De una imagen a un objeto 3D

**Se mide, no se adivina.** El modelo se pone encima de la imagen, el programa dice en metros qué sobra y qué falta, y el parecido es un número que sube en cada pasada. Sirve para cualquier IA con terminal: solo hace falta `ffusion-cli`. No usa internet ni tarjeta gráfica.

Antes de empezar, lee `lecciones.md`, que está al lado. Al terminar, escribe en ella lo que hayas aprendido.

## Qué camino tomar

| Tienes… | Camino | Tarda |
|---|---|---|
| Una foto o varias, y lo quieres **ya** | A. Nodo `image_to_3d` | segundos |
| Un objeto de formas claras (muebles, aparatos, herramientas) que habrá que **retocar, romper o animar por piezas** | B. Nodo `object`, con `compara` y `ajusta` | minutos |
| Un adorno orgánico sobre algo construido | Los dos: B para el cuerpo, A para el adorno, unidos con `merge` | |

Si dudas, empieza por A: enseña enseguida las proporciones y sirve de comparación para B.

## Las imágenes

- Lo mejor es **un plano de cuatro vistas**: frente, lado, atrás y techo, sin perspectiva y con el fondo liso o transparente. Si se puede elegir la imagen, pide eso. La segunda vista que más ayuda es la de lado.
- Una imagen por vista: si vienen juntas en una lámina, recórtalas.
- La de lado se mira con **el frente hacia la izquierda**; la de techo, con **el frente abajo**.
- Con foto normal, cuanto más lejos y con más zum, mejor: de cerca, la perspectiva engorda lo que está delante.
- Averigua o pregunta el **alto real en metros**. Todo lo demás sale de ahí.

## Antes de tocar nada: mirar

Abre la imagen, amplíala y escribe la lista de lo que **de verdad** hay: piezas, cortes de color, huecos. Cuenta lo que se repite (patas, tablas, botones, radios): es lo primero que delata una copia. Lo que no se ve no se inventa: se deduce de cómo funciona el objeto.

## Camino A: `image_to_3d`

Con `python/ffusion.py` (di dónde está el programa en la variable `FFUSION_CLI`):

```python
import ffusion
p = ffusion.Project()
p.add("image_to_3d", name="objeto", front="/ruta/frente.png", side="/ruta/lado.png", height=0.6)
p.save("objeto.ffp")
p.render("objeto.png", final=True, samples=32)
```

Sin Python, escribe tú el `.ffp`; es un JSON:

```json
{"format": "fracture-fusion", "version": 2, "display": 1, "timeline": {"last": 120, "fps": 24},
 "nodes": [{"id": 1, "type": "image_to_3d", "name": "objeto", "position": [0, 0], "inputs": [],
            "params": {"front": "/ruta/frente.png", "side": "/ruta/lado.png", "height": 0.6}}]}
```

| Se ve | Cambia |
|---|---|
| Un mueble o una caja sale hinchado | `roundness` a 0,2 (0 es recto, 1 es redondo) |
| Con una sola foto, demasiado gordo o demasiado plano | `thickness`; mejor aún, da la foto de lado |
| Las piezas finas salen rotas | `detail` a 220 o más |
| Se come una parte o deja fondo pegado | recorta tú la imagen, guárdala con transparencia y pon `remove_background` a `no` |
| La izquierda y la derecha salen iguales y no debían | `symmetric` a `no` |
| De lado está al revés | `side_front` a `right` |
| Es un recipiente y sale macizo | `hollow` a `true`; la pared, en `wall` |
| Demasiado mate o demasiado brillante | `roughness` |

Míralo desde varios giros, no solo de frente: `ffusion-cli render objeto.ffp --set objeto.turn=60 --final -o giro.png`.

## Camino B: `object`, `compara` y `ajusta`

El objeto se escribe con una pieza por renglón, en metros. Y es arriba, el suelo es 0 y el frente mira a +Z:

```
# Mesa
caja X Y Z ancho alto fondo madera redondo 0,006      (Y es la base de la pieza)
cilindro X Y Z radio alto metal
esfera X Y Z radio cerámica blanca
torno X Y Z radio altura radio altura … cerámica      (el perfil de lo torneado)
tubo radio X Y Z X Y Z … latón                        (asas, cables, patas curvas)
```

Detrás van el material, el color y, si hace falta, `gira`, `inclina`, `ladea`, `rugoso`, `repite N X Y Z` o `espejo` (la misma pieza al otro lado). `ffusion-cli nodes` explica todo lo demás.

1. **Bloque.** Solo las piezas grandes, con medidas a ojo: `p.add("object", name="objeto", parts=texto)`.
2. **Ajustar los números.** El programa mueve las medidas hasta que la silueta cae en la de las imágenes. No toca formas, materiales ni ceros:

   ```
   ffusion-cli ajusta bloque.ffp frente.png --side frente lado.png --side lado -o ajustado.ffp
   ```

   Da siempre dos vistas si las tienes: con una sola, el fondo se queda como lo escribiste. Lo que no se ajusta es lo que falta: una pieza que no está escrita no aparece.
3. **Comparar** y mirar la hoja (referencia, modelo, contornos y diferencias):

   ```
   ffusion-cli compara ajustado.ffp frente.png --side frente -o hoja.png
   ```

   `--side`: `frente`, `lado`, `izquierda`, `atras` o `techo`. Dice en metros dónde falta o sobra forma y qué zonas tienen mal el color.
4. **Corregir lo peor primero**: contorno, después piezas que faltan, después color. **No pases a los detalles hasta que la silueta llegue a 0,85**: un detalle no arregla una mala silueta.
5. Repite desde el 2. Guarda cada versión con su número: si una pasada baja, se vuelve a la anterior.

## Cuándo está listo

| Medida | Meta | Si no llega |
|---|---|---|
| Silueta | 0,93 o más | en la hoja, lo que falta y lo que sobra, de mayor a menor |
| Borde | 1,5 % del alto o menos | la pieza que más se separa está corrida o mal de tamaño |
| Color (ΔE medio) | 18 o menos | mira las zonas peores: muchas son piezas corridas, no pintura |

Y además:
- Las otras vistas también, y un render final desde tres giros. Un modelo que solo se ve bien de frente está a medias.
- Lo que el número no ve (vidrio, pelo, llamas, partes que el recorte se comió) se mira a ojo y se dice.
- Enseña la referencia y el modelo juntos, con el número tal como salió, aunque no llegue a la meta.

## Aprender

Al cerrar cada objeto, añade a `lecciones.md` un renglón por cada cosa que hubo que rehacer: **síntoma → causa → arreglo**. Si algo dejó de ser verdad, bórralo. No apuntes datos privados de nadie: el archivo es público.
