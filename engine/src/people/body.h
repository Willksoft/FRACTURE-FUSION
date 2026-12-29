#pragma once

#include "ff/geometry.h"
#include "people/library.h"

namespace ff::people {

/// Cómo es una persona.
struct Looks {
    bool female = true;
    double age = 30, weight = 0.5, muscle = 0.5;
    double height = 0;  ///< En metros; 0, la normal para su edad y sexo.
    std::string ancestry = "caucasian";
    int seed = 1;
    double skin = 0.3;
    std::string hair = "long";
    Vec3 hairColor = Vec3::Zero(), eyes = Vec3::Zero();
    std::string outfit = "tshirt";
    Vec3 top = Vec3::Zero(), bottom = Vec3::Zero();

    uint64_t key() const;
};

/// Identificador y nombre de los peinados y de los conjuntos de ropa.
const std::vector<std::pair<std::string, std::string>>& hairNames();
const std::vector<std::pair<std::string, std::string>>& outfitNames();

/// Medidas que necesita el movimiento, en metros. La postura de partida tiene
/// las suelas en y = 0, los tobillos en z = 0 y mira hacia +Z.
struct Measures {
    float height = 0;   ///< Sin zapatos.
    float thigh = 0, shin = 0, ankle = 0;  ///< `ankle`: altura del tobillo sobre el suelo.
    float heelBack = 0, ball = 0, toe = 0;  ///< Del tobillo al talón, a donde se doblan los dedos y a la punta.
    float ballUp = 0;                       ///< Altura a la que se doblan los dedos.
    float upperArm = 0, foreArm = 0;
    float seat = 0;        ///< De la cadera a la parte de atrás del muslo.
    float lap = 0;         ///< De la cadera a la de delante, donde se apoyan las manos al sentarse.
    float skirtSide = 0;   ///< Medio ancho de la falda a la altura de las manos; 0 sin falda.
    float chestFront = 0;  ///< Del hombro a la superficie del pecho, hacia delante.
    float bellyFront = 0;
    float hipSide = 0;     ///< Medio ancho de la cadera, con ropa.
    Vec3 chin = Vec3::Zero();  ///< Respecto a la articulación de la cabeza.
};

/// Persona en reposo, lista para mover. Se calcula una vez y se guarda.
struct Body {
    Geometry rest;
    std::vector<Vec3> heads, tails;  ///< Extremos de cada hueso.
    Weights weights;                 ///< Por punto de `rest`.
    Measures measures;
    int32_t skirtFrom = 0, skirtTo = 0;  ///< Puntos de tela suelta, que las piernas empujan.
    /// Punto del interior de la boca y la piel que lo tapa: al moverse la cara no debe atravesarla.
    struct Covered {
        int32_t point;
        std::array<int32_t, 3> skin;
        Vec3 blend;
        float behind;  ///< Lo que tiene que quedar detrás, en metros.
    };
    std::vector<Covered> covered;
    /// Puntos repartidos por el tronco y los muslos, con la ropa: por ellos no pasan las manos.
    std::array<std::vector<int32_t>, 4> solid;  ///< Muslo izquierdo, muslo derecho, tronco y falda.
    bool female = true;
    double age = 30;
};

/// Lanza std::runtime_error si faltan los archivos.
std::shared_ptr<const Body> bodyOf(const Looks& looks);

/// Altura media en metros.
double usualHeight(bool female, double age);

}  // namespace ff::people
