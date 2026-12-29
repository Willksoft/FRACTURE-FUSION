# Prueba la línea de comandos como la usaría una persona.
file(REMOVE_RECURSE ${WORK})
file(MAKE_DIRECTORY ${WORK})
# Con una carpeta de datos vacía da igual lo que haya descargado quien prueba.
set(ENV{FF_DATA} ${WORK}/datos)

function(run expected)
  execute_process(COMMAND ${CLI} ${ARGN} WORKING_DIRECTORY ${WORK}
    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(expected STREQUAL "ok" AND NOT code EQUAL 0)
    message(FATAL_ERROR "Debía funcionar: ${ARGN}\ncódigo ${code}\n${out}${err}")
  elseif(expected STREQUAL "error" AND (code EQUAL 0 OR NOT code MATCHES "^[0-9]+$" OR err STREQUAL ""))
    message(FATAL_ERROR "Debía fallar con un mensaje: ${ARGN}\ncódigo ${code}\n${out}${err}")
  endif()
  set(out "${out}" PARENT_SCOPE)
  set(err "${err}" PARENT_SCOPE)
endfunction()

function(expect text pattern)
  if(NOT "${text}" MATCHES "${pattern}")
    message(FATAL_ERROR "Se esperaba «${pattern}» en:\n${text}")
  endif()
endfunction()

run(ok nodes)
expect("${out}" "voronoi_fracture")

file(GLOB examples ${EXAMPLES}/*.ffp)
list(LENGTH examples count)
if(count LESS 3)
  message(FATAL_ERROR "Faltan ejemplos en ${EXAMPLES}")
endif()
foreach(example ${examples})
  run(ok info ${example} --allow-scripts)
  if("${out}${err}" MATCHES "error|aviso")
    message(FATAL_ERROR "${example} tiene problemas:\n${out}${err}")
  endif()
endforeach()

# Exportar con un valor cambiado: tantas piezas como se piden.
run(ok export ${EXAMPLES}/cubo-roto.ffp --set fractura.pieces=17 -o piezas.obj)
file(STRINGS ${WORK}/piezas.obj objects REGEX "^o pieza_")
list(LENGTH objects pieces)
if(NOT pieces EQUAL 17)
  message(FATAL_ERROR "Se esperaban 17 piezas y hay ${pieces}")
endif()
# El formato lo decide la extensión.
foreach(kind glb stl ply)
  run(ok export ${EXAMPLES}/ladrillos.ffp --node ladrillo -o muro.${kind})
  file(SIZE ${WORK}/muro.${kind} size)
  if(size LESS 200)
    message(FATAL_ERROR "muro.${kind} está vacío")
  endif()
endforeach()
run(error export ${EXAMPLES}/cubo-roto.ffp -o a.fbx)
# USD y vídeo llevan toda la animación en un archivo.
run(ok export ${EXAMPLES}/cubo-roto.ffp --frames 1-3 -o todo.usda)
expect("${out}" "Guardado: todo.usda")
run(error export ${EXAMPLES}/cubo-roto.ffp --frames 1-3 -o todo.avi)
run(error export ${EXAMPLES}/cubo-roto.ffp -o cubo.vdb)
# Una composición es una imagen: no necesita tarjeta gráfica ni se exporta como malla.
set(small --set render.width=64 --set render.height=36 --set render.samples=1 --set cielo.width=64 --set cielo.height=36)
run(ok render ${EXAMPLES}/composicion.ffp ${small} -o compuesta.png)
run(ok export ${EXAMPLES}/composicion.ffp ${small} -o compuesta.jpg)
run(ok export ${EXAMPLES}/composicion.ffp ${small} --frames 1-2 -o compuesta.avi)
run(error export ${EXAMPLES}/composicion.ffp ${small} -o compuesta.obj)
run(ok info ${EXAMPLES}/composicion.ffp ${small})
expect("${out}" "titulo: imagen de 64x36")
run(ok export ${EXAMPLES}/cubo-roto.ffp --node caja -o caja.obj)
file(STRINGS ${WORK}/caja.obj objects REGEX "^o pieza_")
if(objects)
  message(FATAL_ERROR "El nodo «caja» no debería tener piezas")
endif()

# Un proyecto antiguo sin tiempo da lo mismo en cualquier fotograma, y las
# secuencias se numeran.
run(ok export ${EXAMPLES}/muro-bola.ffp --frames 2-4 -o cae.obj)
file(MD5 ${WORK}/cae_0002.obj two)
file(MD5 ${WORK}/cae_0004.obj four)
if(two STREQUAL four)
  message(FATAL_ERROR "La animación no avanza")
endif()
run(ok export ${EXAMPLES}/muro-bola.ffp --frame 4 -o cuatro.obj)
file(MD5 ${WORK}/cuatro.obj alone)
if(NOT alone STREQUAL four)
  message(FATAL_ERROR "Un fotograma suelto debe ser igual que en la secuencia")
endif()
run(error export ${EXAMPLES}/muro-bola.ffp --frames 5-2 -o a.obj)
run(error export ${EXAMPLES}/muro-bola.ffp --frame 0 -o a.obj)

run(error)
run(error bailar)
run(error info)
run(error info no-existe.ffp)
run(error export ${EXAMPLES}/cubo-roto.ffp)
run(error export ${EXAMPLES}/cubo-roto.ffp -o no/existe/a.obj)
run(error export ${EXAMPLES}/cubo-roto.ffp -o a.obj --node nada)
run(error export ${EXAMPLES}/cubo-roto.ffp -o a.obj --set fractura.pieces=muchas)
run(error export ${EXAMPLES}/cubo-roto.ffp -o a.obj --set fractura.nada=1)
run(error export ${EXAMPLES}/cubo-roto.ffp -o a.obj --set tonteria)
run(error render ${EXAMPLES}/cubo-roto.ffp -o a.png --size 10)
run(error render ${EXAMPLES}/cubo-roto.ffp -o)

# El código de un proyecto solo se ejecuta con permiso; las extensiones, si se piden.
run(error info ${EXAMPLES}/escalera-python.ffp)
expect("${err}" "--allow-scripts")
run(ok nodes --extensions ${EXAMPLES}/../extensions)
expect("${out}" "torcer")
expect("${out}" "Grados por metro")

# El render final no necesita tarjeta gráfica.
run(ok render ${EXAMPLES}/cubo-roto.ffp -o final.png --size 160x100 --final --samples 2)
file(SIZE ${WORK}/final.png size)
if(size LESS 2000)
  message(FATAL_ERROR "El render final parece vacío")
endif()
run(error render ${EXAMPLES}/cubo-roto.ffp -o final.png --final --samples 0)

# Un vídeo lleva su sonido y, si se piden, sus subtítulos.
file(COPY ${DATA}/tono.ogg DESTINATION ${WORK})
file(WRITE ${WORK}/habla.ffp [=[{"format": "fracture-fusion", "version": 1, "display": 3, "timeline": {"frames": 24, "fps": 24}, "nodes": [
 {"id": 1, "type": "box", "name": "caja", "position": [0, 0], "inputs": [], "params": {}},
 {"id": 2, "type": "sound", "name": "tono", "position": [0, 100], "inputs": [1], "params": {"file": "tono.ogg", "start": 0.25}},
 {"id": 3, "type": "voice", "name": "ana", "position": [0, 200], "inputs": [2], "params": {"text": "Hola, mundo.", "start": 0.5}}]}]=])
run(ok render habla.ffp -o habla.avi --frames 13-15 --size 32x32 --final --samples 1 --no-denoise --subtitles)
file(READ ${WORK}/habla.srt srt)
expect("${srt}" "00:00:00,000 --> [^\n]*\nHola, mundo\\.")
file(READ ${WORK}/habla.avi avi HEX)
string(REGEX MATCHALL "30317762" tracks "${avi}")  # «01wb», un trozo de sonido
list(LENGTH tracks count)
if(count LESS 3)
  message(FATAL_ERROR "El vídeo no lleva sonido: ${count} trozos")
endif()
run(error render habla.ffp -o habla.png --subtitles)
run(error render habla.ffp -o habla.avi --set tono.file=no-existe.wav)

if("$ENV{FF_REQUIRE_VULKAN}")
  run(ok render ${EXAMPLES}/cubo-roto.ffp -o imagen.png --size 320x200)
  file(SIZE ${WORK}/imagen.png size)
  if(size LESS 2000)
    message(FATAL_ERROR "La imagen parece vacía")
  endif()
endif()

# Parecido con una imagen: un bloque oscuro, la mitad de ancho que de alto, sobre un fondo liso.
string(REPEAT "~" 60 blank)
string(REPEAT "~" 20 side)
string(REPEAT " " 20 block)
string(REPEAT "${blank}" 10 margin)
string(REPEAT "${side}${block}${side}" 40 middle)
file(WRITE ${WORK}/bloque.pgm "P5\n60 60\n255\n${margin}${middle}${margin}")
file(WRITE ${WORK}/bloque.ffp [[{"format": "fracture-fusion", "version": 2, "display": 1, "nodes": [
  {"id": 1, "type": "object", "name": "bloque", "position": [0, 0], "inputs": [], "params": {"parts": "caja 0 0 0 0,3 1 0,4 goma"}}]}]])
run(ok compara bloque.ffp bloque.pgm --side frente -o hoja.png)
expect("${out}" "Silueta 0,[56].*Falta forma")
if(NOT EXISTS ${WORK}/hoja.png)
  message(FATAL_ERROR "No se ha guardado la hoja")
endif()
run(ok ajusta bloque.ffp bloque.pgm --side frente --seconds 5 -o ajustado.ffp)
expect("${out}" "Silueta: de 0")
file(READ ${WORK}/ajustado.ffp fitted)
expect("${fitted}" "caja 0 0 0 0,(49|5)[0-9]* (1|0,99|1,00)[0-9]* 0,4 goma")
run(ok foto bloque.pgm --alto 0.2 --hueco -o hueco.ffp)
run(ok info hueco.ffp)
run(error foto bloque.pgm --alto mucho -o mal.ffp)
run(error foto -o mal.ffp)
run(error compara bloque.ffp)
run(error compara bloque.ffp no-existe.png)
run(error compara bloque.ffp bloque.pgm --side dentro)
run(error ajusta bloque.ffp bloque.pgm --side frente)

# Estudio: guion, creación al momento, sonidos y servidor para ayudantes de IA.
run(ok guion -o carta.ffp --planos)
expect("${out}" "Guardado")
run(ok crea "una mujer mayor con abrigo rojo y una taza azul" -o mesa.ffp)
run(error crea "un zxcvb" -o nada.ffp)
run(ok sonido "trueno lejano" -o trueno.wav)
run(error sonido "zxcvb" -o nada.wav)
run(ok export ${EXAMPLES}/cubo-roto.ffp -o heroe.glb)
run(ok trae heroe.glb -o heroe.ffp)
run(ok efecto "que eche humo negro" --proyecto heroe.ffp)
expect("${out}" "Guardado")
run(error efecto "que baile salsa" --proyecto heroe.ffp)
run(ok trae ${EXAMPLES}/texturas/baldosa.png -o foto.ffp)
run(ok croma ${EXAMPLES}/texturas/baldosa.png --fondo ${EXAMPLES}/texturas/baldosa.png -o fondo.ffp)
run(ok croma ${EXAMPLES}/texturas/baldosa.png --proyecto heroe.ffp -o sobre.ffp)
file(READ ${WORK}/sobre.ffp over)
expect("${over}" "image_render")
run(error trae no-existe.glb -o nada.ffp)
file(WRITE ${WORK}/pide.txt [=[{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/list"}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"modelar","arguments":{"proyecto":"copa.ffp","nombre":"Trofeo","piezas":"cilindro 0 0 0 0.05 0.02 madera\ncono 0 0.02 0 0.04 0.2 oro"}}}
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"cambiar","arguments":{"proyecto":"copa.ffp","cambios":[{"accion":"poner","nodo":"Trofeo","dato":"turn","valor":30}]}}}
{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"ver_imagen","arguments":{"proyecto":"copa.ffp","ancho":64,"alto":64,"muestras":1}}}
{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"crear","arguments":{"proyecto":"../fuera.ffp","frase":"una taza"}}}
{"jsonrpc":"2.0","id":7,"method":"no/existe"}
{"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"importar","arguments":{"proyecto":"efecto.ffp","archivo":"heroe.glb"}}}
{"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"efecto","arguments":{"proyecto":"efecto.ffp","efecto":"que se convierta en oro"}}}
{"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"exportar","arguments":{"proyecto":"efecto.ffp","archivo":"salida/heroe.avi","hasta":2,"ancho":64,"alto":48,"muestras":1}}}
{"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"exportar","arguments":{"proyecto":"efecto.ffp","archivo":"heroe.glb"}}}
{"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"importar","arguments":{"proyecto":"efecto.ffp","archivo":"../secreto.glb"}}}
{"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"croma","arguments":{"proyecto":"efecto.ffp","toma":"salida/heroe.avi"}}}
{"jsonrpc":"2.0","id":15,"method":"tools/call","params":{"name":"foto_a_3d","arguments":{"proyecto":"foto3d.ffp","frente":"bloque.pgm","alto":2}}}
{"jsonrpc":"2.0","id":16,"method":"tools/call","params":{"name":"comparar","arguments":{"proyecto":"bloque.ffp","nodo":"bloque","imagen":"bloque.pgm","ajustar":true}}}
{"jsonrpc":"2.0","id":14,"method":"tools/call","params":{"name":"buscar_nodos","arguments":{"texto":"croma"}}}
esto no es json
]=])
execute_process(COMMAND ${CLI} mcp ${WORK} INPUT_FILE ${WORK}/pide.txt RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "El servidor MCP ha fallado: ${code}\n${err}")
endif()
expect("${out}" "\"id\":1,\"result\":{\"protocolVersion\":\"2025-06-18\"")
expect("${out}" "Creado: Trofeo")
expect("${out}" "\"id\":4,\"result\":{\"content\":.{\"type\":\"text\"")
expect("${out}" "image/png")
expect("${out}" "fuera de la carpeta")
expect("${out}" "-32601")
expect("${out}" "-32700")
expect("${out}" "Importado: ")
expect("${out}" "Oro")
expect("${out}" "Guardado: heroe.avi")
expect("${out}" "Ya existe heroe.glb")
expect("${out}" "image_key")
expect("${out}" "Creado: bloque")
expect("${out}" "Ajustado:")
if(EXISTS ${WORK}/../fuera.ffp)
  message(FATAL_ERROR "El servidor MCP ha escrito fuera de su carpeta")
endif()
# Una película se hace por partes, sigue por donde iba y se junta al final.
set(short --size 32x18 --quality borrador)
run(ok film ${EXAMPLES}/cubo-roto.ffp -o corto.avi --frames 1-3 --part 2/2 ${short})
expect("${out}" "Parte 2 de 2 terminada")
if(EXISTS ${WORK}/corto.avi)
  message(FATAL_ERROR "Con una sola parte no se puede juntar la película")
endif()
run(ok film ${EXAMPLES}/cubo-roto.ffp -o corto.avi --frames 1-3 ${short})
expect("${err}" "2 ya estaban")
expect("${out}" "Guardado: corto.avi")
run(error film ${EXAMPLES}/cubo-roto.ffp -o corto.avi --part 3 ${short})
run(error film ${EXAMPLES}/cubo-roto.ffp -o corto.avi --quality mejor)
run(error film ${EXAMPLES}/cubo-roto.ffp)
# La lista de descargas no necesita internet.
run(ok download)
expect("${out}" "sofa_02")
run(error download casa sofa_02)
