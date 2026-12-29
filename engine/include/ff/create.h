#pragma once

#include "ff/graph.h"

#include <filesystem>
#include <optional>

/// Crear personajes y objetos a partir de una descripción corta en español. Sin
/// internet y al momento; lo que sale son nodos normales que se pueden tocar.
namespace ff::create {

struct Person {
    std::string name;
    std::string sex = "female";  ///< O "male".
    double age = 32, weight = 0.5, muscle = 0.5, height = 1.65, skin = 0.3;
    std::string ancestry = "caucasian";
    int seed = 1;
    std::string words;  ///< La descripción, para elegir el peinado, la ropa y la voz.
    std::optional<Vec3> hairColor, eyes, top, bottom;
    double pitch = 0, speed = 1;  ///< De la voz.
    std::string voice;            ///< Vacía: la que le vaya.
};

/// «mujer de 60 años, pelo blanco corto, abrigo rojo, voz grave».
Person person(std::string_view name, std::string_view description);

/// Pone los valores del nodo «Persona» o «Voz» que correspondan a esa persona.
ParamMap look(const Person& person, const NodeType& human);
ParamMap voice(const Person& person, const NodeType& voice);

struct Object {
    std::string name;
    std::string type;  ///< Nodo que lo hace.
    ParamMap params;
};

/// Un objeto conocido: «taza roja», «mesa de madera oscura grande». Nada si no se conoce.
std::optional<Object> object(std::string_view description);
/// Un sonido descrito: «lluvia», «pasos», «música triste», o un archivo. Nada si no se conoce.
std::optional<Object> sound(std::string_view description, bool music = false);
/// Nombres de los que se conocen.
std::vector<std::string> objects();

/// Lee una petición como «crea una mujer mayor con abrigo rojo y ponla junto a una taza
/// azul» y añade los nodos al grafo, unidos a la escena que se ve. Devuelve lo añadido;
/// vacío si no se entiende nada.
std::vector<NodeId> add(Graph& graph, std::string_view request);
/// Añade un objeto de piezas o un efecto de sonido ya hecho, colocado como los demás.
NodeId add(Graph& graph, const Object& object);

/// Trae un archivo a la escena: un personaje o modelo (glb, fbx, usd, obj...), una animación
/// (abc), humo (vdb), una imagen o un vídeo. Los modelos llegan de pie en el suelo y a tamaño
/// real. `folder` es la del proyecto. Devuelve el nodo que hay que usar. Lanza std::runtime_error.
NodeId bring(Graph& graph, const std::filesystem::path& file, const std::filesystem::path& folder);

/// Fotos de un mismo objeto. Solo hace falta la de frente; la de lado es la que más ayuda.
struct Photos {
    std::filesystem::path front, side, back, top;
    double height = 0;  ///< En metros. 0: el que trae el nodo.
    std::optional<bool> hollow;  ///< Vacío por dentro. Sin decirlo, según el nombre de la foto: «taza», «jarrón»...
};
/// Si algo que se llama así suele estar vacío por dentro y abierto: «taza», «jarrón», «cuenco».
bool vessel(std::string_view name);
/// Hace un objeto en 3D con sus fotos y lo pone en la escena. Lanza std::runtime_error.
NodeId photos(Graph& graph, const Photos& photos, const std::filesystem::path& folder);

/// De qué habla una frase como «que arda el robot»: lo que se nombre o, si no se nombra
/// nada, lo último que se trajo o la primera persona. kNoNode si no hay nada en 3D.
NodeId subject(const Graph& graph, std::string_view request);

/// Pone un efecto a algo de la escena: «que arda», «que se desintegre», «aura azul», «de oro».
/// Tiene en cuenta su tamaño y por dónde se mueve. Con `start`, empieza en ese fotograma.
/// Devuelve lo añadido; vacío si no se conoce el efecto.
std::vector<NodeId> effect(Graph& graph, NodeId subject, std::string_view request, const std::filesystem::path& folder, int start = 1);
/// Los efectos que se conocen, cada uno con una frase de ejemplo.
std::vector<std::string> effects();

/// Recorta una toma grabada sobre un fondo de color, que se detecta solo, y la pone delante
/// de `background` o, si está vacío, de la escena en 3D. Si no hay fondo de color, recorta a
/// la persona con la IA del equipo. Devuelve la imagen final.
NodeId chroma(Graph& graph, const std::filesystem::path& file, const std::filesystem::path& background, const std::filesystem::path& folder);

}  // namespace ff::create
