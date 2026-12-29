# Lecciones

Cada renglón: lo que se nota → por qué pasa → cómo se arregla. Se lee antes de empezar y se escribe al terminar.

## Medir

- «No se parece» aunque estén todas las piezas → se hizo de memoria → vuelve a la imagen y mide el ancho entre el alto de cada pieza.
- Las vistas de un plano no casan entre sí → casi ningún dibujo es exacto → elige una para cada medida (el frente para ancho y alto, el lado para el fondo) y no intentes contentar a todas.
- En una foto de cerca, lo de delante sale más grande → es la perspectiva → no persigas el último 3 % de silueta con una foto así; dilo y sigue.
- Una zona da mal color y la pintura es la correcta → la pieza está corrida y se compara con lo de al lado → corrige primero el sitio y vuelve a medir.
- La silueta sube y a la vista empeora → el recorte de la referencia incluye una sombra o le falta un trozo → mira el contorno en la hoja antes de fiarte del número.

## Forma

- El número no pasa de 0,8 por más que se afinen detalles → falla una pieza grande → quita los detalles, deja el bloque y ajusta otra vez.
- `ajusta` no mejora una zona → ahí falta una pieza, o la forma no es la suya (una caja donde va un torno) → añádela o cámbiala; el ajuste solo mueve números.
- `ajusta` deja una medida rara en el fondo → solo se le dio la vista de frente → añade la de lado.
- Dos patas que deberían ser iguales salen distintas → se escribieron con medidas distintas desde el principio → escríbelas con el mismo número, o usa `espejo`: lo que empieza igual se mueve junto.
- Parece de juguete → cantos vivos, todo del mismo grosor y un solo color → `redondo` de 3 a 8 mm en muebles, grosores distintos y dos o tres materiales.
- Una mesa ajustada se queda en 0,94 → faltaban las escuadras entre las patas y el tablero, y `compara` lo decía: «Falta forma en…» justo en las esquinas → una caja inclinada en cada una y otro `ajusta`: 0,98.
- Las juntas quedan toscas → se dejó un hueco de verdad entre las piezas → una junta es una línea de 1 a 2 mm, o va en el dibujo de la textura.

## De una foto

- Un objeto de caras planas sale como un cojín → el programa supone que lo que no ve es redondo → `roundness` a 0,2.
- Con una sola foto, los pies, la nariz o lo que sale hacia delante queda plano → esa medida no está en la foto → da la vista de lado.
- Un vaso o una taza sale macizo → una silueta no enseña el interior → si se va a ver por dentro, hazlo con `torno` en un `object`.
- Desaparece un travesaño fino o queda un trozo de sombra → en el suelo, la sombra y lo fino se confunden → fondo liso sin sombra, o recorta tú la imagen con transparencia.
- Un sillón, una silla o una lámpara con brazos sale hecho un bloque → una sola foto no dice qué va delante y qué detrás → da frente y lado; con las dos, brazos y patas salen en su sitio.
- La sombra o el brillo de la foto se queda pintado en el objeto → la imagen se usa tal cual → elige una foto con luz suave y pareja.

## Color y material

- «madera oscura» sale gris → «claro» y «oscuro» cambian el color escrito, y sin color parten del gris → di el color: `madera marrón oscura`.
- Negro o gris sin vida en la sombra → color demasiado oscuro → casi nada es negro del todo: sube un poco y dale algo de brillo.
- El oro parece mostaza → demasiado saturado → `latón` o un tono más claro y más gris; el reflejo pone el resto.
- Parece plastilina → todo con el mismo brillo → cambia `rugoso` de una pieza a otra.

## Con fotos de cámara de verdad

- **Un objeto torneado con una sola foto sale muy bien**: jarrones, macetas, vasos, lámparas. Aunque la foto esté tomada un poco desde arriba: el programa la endereza con las curvas de la boca y de la base.
- **Un sofá, una mesa o un bolso con una sola foto no salen**, y menos si la foto está de medio lado: el fondo se inventa. Pide la de lado, o hazlo por piezas con `object`.
- Lo blanco sobre fondo blanco se recorta con ayuda de la IA. Si aun así falta un trozo, recorta la imagen y pon `remove_background` a `no`.
- Un asa impide enderezar la foto: para una taza, foto a su altura.
