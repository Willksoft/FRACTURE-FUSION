#pragma once

#include "ff/graph.h"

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

}  // namespace ff::create
