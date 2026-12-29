#include "ff/create.h"
#include "cook_helpers.h"

#include <catch2/catch_test_macros.hpp>

using namespace ff;

TEST_CASE("una persona sale de su descripción", "[create]") {
    const auto a = create::person("Rosa", "mujer de 60 años, pelo blanco corto, abrigo rojo, voz grave");
    CHECK(a.sex == "female");
    CHECK(a.age == 60);
    REQUIRE(a.top);
    CHECK(a.top->x() > 2 * a.top->y());
    REQUIRE(a.hairColor);
    CHECK(a.hairColor->minCoeff() > 0.6f);
    CHECK(a.pitch < 0);
    const auto b = create::person("Leo", "niño de 8 años");
    CHECK(b.sex == "male");
    CHECK(b.height < 1.4);
    CHECK(create::person("Ana", "").sex == "female");
    CHECK(create::person("Luis", "").sex == "male");
    CHECK(create::person("Marta", "45").age == 45);
    CHECK(create::person("Ana", "").seed == create::person("Ana", "").seed);
    CHECK(create::person("Ana", "").seed != create::person("Eva", "").seed);
}

TEST_CASE("todos los objetos conocidos se crean y tienen forma", "[create]") {
    for (const std::string& name : create::objects()) {
        INFO(name);
        const auto o = create::object(name);
        REQUIRE(o);
        Graph g;
        const NodeId id = g.addNode(o->type);
        for (const auto& [key, value] : o->params) g.setParam(id, key, value);
        const auto result = Cooker().cook(g, id);
        REQUIRE(result.geometry);
        CHECK(result.reports.at(id).message == "");
        CHECK(result.geometry->pointCount() > 20);
        CHECK(result.geometry->bounds().min.y() > -0.05f);
    }
    CHECK_FALSE(create::object("concepto abstracto"));
}

TEST_CASE("una frase crea varias cosas y las une a la escena", "[create]") {
    Graph g;
    const auto made = create::add(g, "crea una mujer mayor con abrigo rojo que diga «hola a todos», una mesa de madera, una taza azul y música triste");
    std::map<std::string, int> types;
    for (const NodeId id : made) ++types[g.find(id)->type];
    CHECK(types["human"] == 1);
    CHECK(types["voice"] == 1);
    CHECK(types["furniture"] == 1);
    CHECK(types["object"] == 1);
    CHECK(types["foley"] == 1);
    CHECK(g.upstream(g.displayNode()).size() == made.size());
    // Lo siguiente se añade a lo que ya hay, sin quitar nada.
    const auto more = create::add(g, "añade una silla y una vela");
    CHECK(more.size() == 2);
    CHECK(g.upstream(g.displayNode()).size() == made.size() + 2);
    CHECK(create::add(g, "blablabla").empty());
    CHECK(create::add(g, "").empty());
}
