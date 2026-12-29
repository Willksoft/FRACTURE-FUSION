// Personas que actúan: el cuerpo se prepara una vez y cada fotograma solo lo mueve.
#include "ff/speech.h"
#include "nodes/nodes.h"
#include "people/pose.h"

#include <cmath>

namespace ff::nodes {
namespace {

people::Looks looksOf(const CookContext& c) {
    people::Looks l;
    l.female = c.getString("sex") == "female";
    l.age = c.getFloat("age");
    l.weight = c.getFloat("weight");
    l.muscle = c.getFloat("muscle");
    l.height = c.getFloat("height");
    l.ancestry = c.getString("ancestry");
    l.seed = c.getInt("seed");
    l.skin = c.getFloat("skin");
    l.hair = c.getString("hair");
    l.hairColor = c.getVec3("hair_color");
    l.eyes = c.getVec3("eyes");
    l.outfit = c.getString("outfit");
    l.top = c.getVec3("top_color");
    l.bottom = c.getVec3("bottom_color");
    return l;
}

Geometry human(CookContext& c) {
    std::vector<people::Order> orders;
    try {
        orders = people::readActing(c.getString("acting"));
    } catch (const std::invalid_argument& e) {
        throw CookError(e.what());
    }
    const auto looks = looksOf(c);
    if (looks.height > 0 && looks.age >= 18 && (looks.height < 1.3 || looks.height > 2.2)) c.warn("Con esa altura, las proporciones de una persona adulta se fuerzan mucho");
    const auto body = people::bodyOf(looks);
    c.checkCancelled();
    const people::Performance performance(body, std::move(orders), c.getVec3("position"), float(c.getFloat("turn") * kPi / 180), looks.seed);
    Geometry g = body->rest;  // comparte caras, materiales e imágenes: solo cambian los puntos
    g.editPositions() = performance.at(c.seconds(), c.hasInput(0) ? Mouth::of(c.input(0)) : Mouth{});
    return g;
}

}  // namespace

void registerHuman(Registry& registry) {
    registry.add({.id = "human", .label = "Persona", .category = category::cinema,
                  .description = "Una persona vestida que anda, gesticula, se emociona y habla. Cada número de «Cara» da una persona distinta. Lo que hace se escribe en «Actuación», y si se conecta una «Voz», mueve los labios con ella.",
                  .inputs = {{"Voz", true}},
                  .params = {ParamSpec::choice("sex", "Sexo", {{"female", "Mujer"}, {"male", "Hombre"}}),
                             ParamSpec::real("age", "Edad", 30, 5, 90).limits(5, 90),
                             ParamSpec::integer("seed", "Cara", 1, 1, 200).tip("Con cada número sale una persona distinta."),
                             ParamSpec::choice("ancestry", "Ascendencia", {{"caucasian", "Europea"}, {"african", "Africana"}, {"asian", "Asiática"}, {"mixed", "Mezclada"}}),
                             ParamSpec::real("skin", "Tono de piel", 0.3, 0, 1).limits(0, 1).tip("De claro a oscuro, dentro de lo habitual en su ascendencia."),
                             ParamSpec::real("height", "Altura (m)", 0, 0, 2.1).limits(0, 2.5).tip("Sin zapatos. Con 0, la que le toca por edad y sexo."),
                             ParamSpec::real("weight", "Peso", 0.5, 0, 1).limits(0, 1).tip("0,5 es lo normal."),
                             ParamSpec::real("muscle", "Músculo", 0.5, 0, 1).limits(0, 1),
                             ParamSpec::choice("hair", "Peinado", people::hairNames()),
                             ParamSpec::vector("hair_color", "Color del pelo", Vec3(0.20f, 0.12f, 0.075f), 0, 1),
                             ParamSpec::vector("eyes", "Color de los ojos", Vec3(0.36f, 0.22f, 0.12f), 0, 1),
                             ParamSpec::choice("outfit", "Ropa", people::outfitNames()),
                             ParamSpec::vector("top_color", "Color de arriba", Vec3(0.78f, 0.79f, 0.80f), 0, 1),
                             ParamSpec::vector("bottom_color", "Color de abajo", Vec3(0.24f, 0.33f, 0.46f), 0, 1),
                             ParamSpec::vector("position", "Dónde empieza", Vec3::Zero(), -10, 10).tip("El punto donde están los pies."),
                             ParamSpec::real("turn", "Hacia dónde mira (°)", 0, -180, 180).tip("Con 0 mira hacia +Z."),
                             ParamSpec::text("acting", "Actuación", "")
                                 .tip("Un renglón por orden: el segundo y lo que hace. Por ejemplo:\n0 de pie\n1 anda 2 0 3\n5 mira 0 1,6 5\n6 saluda\n7 alegre\n"
                                      "Con «anda» pueden ir varios puntos seguidos, para rodear una mesa.\nTambién: sentado, corre X Y Z, gira 90 (hacia su izquierda), mira al frente, señala X Y Z, asiente, niega, se encoge de hombros, piensa, brazos cruzados, brazos sueltos, habla, "
                                      "triste, enfadado, asustado, sorprendido, serio, asco y tranquilo. Detrás de una emoción puede ir su fuerza, de 0 a 1, y detrás de «anda» o de un gesto, cuánto dura: «en 3». «Habla» dura 4 segundos si no se dice.")},
                  .cook = human, .usesTime = [](const ParamMap&) { return true; }});
}

}  // namespace ff::nodes
