#include "cook_helpers.h"

#include "ff/look.h"
#include "ff/sound.h"
#include "ff/speech.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::map<int, int> cooked;  ///< Cuántas veces se ha calculado cada plano de prueba.

/// Un punto cuya X es el fotograma que se le pide, y que suena todo el rato.
void shotNode() {
    static const bool once = [] {
        Registry::extend({.id = "test_shot", .label = "Prueba", .category = "Prueba", .description = "Para las pruebas.",
                          .inputs = {{"Entrada", true}},
                          .params = {ParamSpec::integer("id", "Número", 0, 0, 9), ParamSpec::boolean("fail", "Falla", false), ParamSpec::boolean("picture", "Imagen", false)},
                          .cook = [](CookContext& c) {
                              ++cooked[c.getInt("id")];
                              if (c.getBool("fail")) throw CookError("roto");
                              if (c.getBool("picture")) {
                                  Geometry g;
                                  auto p = std::make_shared<Picture>(2, 1);
                                  for (Vec4& v : p->color) v = Vec4(float(c.getInt("id")), 0, 0, 1);
                                  g.picture = std::move(p);
                                  return g;
                              }
                              return Geometry::fromPoints({Vec3(float(c.frame()), float(c.getInt("id")), 0)});
                          },
                          .usesTime = [](const ParamMap&) { return true; },
                          .sound = [](const CookContext& c) {
                              const int id = c.getInt("id");
                              return std::vector<SoundCue>{{.file = std::to_string(id) + ".wav", .start = 0.5, .seconds = 10, .who = "Ana", .text = "Hola " + std::to_string(id)}};
                          }});
        return true;
    }();
    (void)once;
    cooked.clear();
}

struct Movie : Bench {
    std::vector<NodeId> shots;
    NodeId film;
    explicit Movie(std::string text, bool picture = false, int count = 3) {
        shotNode();
        graph.setTimeline({240, 24});
        for (int i = 0; i < count; ++i) shots.push_back(add("test_shot", {{"id", i + 1}, {"picture", picture}}));
        film = add("film", {{"shots", std::move(text)}, {"seconds", 2.0}}, shots);
    }
    Geometry at(int frame) {
        const auto r = cooker.cook(graph, film, {}, {}, frame);
        if (!r.geometry) throw std::runtime_error(r.reports.at(film).message);
        return *r.geometry;
    }
};

}  // namespace

TEST_CASE("película: cada plano empieza en su primer fotograma y solo se calcula el que se ve", "[film]") {
    Movie m("1\n2");
    CHECK(m.at(1).positions()[0].isApprox(Vec3(1, 1, 0)));
    CHECK(m.at(24).positions()[0].isApprox(Vec3(24, 1, 0)));
    CHECK(cooked == std::map<int, int>{{1, 2}});
    CHECK(m.at(25).positions()[0].isApprox(Vec3(1, 2, 0)));
    CHECK(m.at(72).positions()[0].isApprox(Vec3(48, 2, 0)));
    CHECK(m.at(73).positions()[0].isApprox(Vec3(1, 3, 0)));  // sin renglón: dura los 2 s de siempre
    CHECK(m.at(120).positions()[0].isApprox(Vec3(48, 3, 0)));
    CHECK(SceneSettings::of(m.at(121)).fade == 0);
}

TEST_CASE("película: un plano roto no estropea los demás", "[film]") {
    Movie m("1\n1\n1");
    m.graph.setParam(m.shots[1], "fail", true);
    CHECK_NOTHROW(m.at(3));
    CHECK_NOTHROW(m.at(60));
    CHECK_THROWS(m.at(30));
}

TEST_CASE("película: un mismo objeto puede salir en varios planos a la vez", "[film]") {
    shotNode();
    Bench b;
    const NodeId actor = b.add("test_shot", {{"id", 1}});
    const NodeId one = b.add("test_shot", {{"id", 2}}, {actor}), two = b.add("transform", {}, {actor});
    const NodeId film = b.add("film", {{"shots", std::string("1\n1")}}, {one, two});
    const auto r = b.cooker.cook(b.graph, film, {}, {}, 30);
    REQUIRE(r.geometry);
    CHECK(r.geometry->positions()[0].x() == Approx(6));
}

TEST_CASE("película: los fundidos mezclan imágenes y pasan por negro los planos en 3D", "[film]") {
    Movie m("1\n1 fundido 0,5", true, 2);
    CHECK(m.at(12).picture->color[0].x() == Approx(1));
    CHECK(m.at(13).picture->color[0].x() == Approx(1 + 0.5 / 12));
    CHECK(m.at(24).picture->color[0].x() == Approx(1 + 11.5 / 12));
    CHECK(m.at(25).picture->color[0].x() == Approx(2));

    Movie solid("1\n1 negro 1", false, 2);
    CHECK(SceneSettings::of(solid.at(6)).fade == 1);
    CHECK(SceneSettings::of(solid.at(24)).fade < 0.1f);
    CHECK(SceneSettings::of(solid.at(25)).fade < 0.1f);
    CHECK(SceneSettings::of(solid.at(40)).fade == 1);
}

TEST_CASE("película: explica los renglones que no entiende", "[film]") {
    for (const auto& [text, part] : std::vector<std::pair<std::string, std::string>>{
             {"1\nmucho", "Plano 2"}, {"0", "durar"}, {"3 volando", "corte"}, {"-1", "duración"}}) {
        Movie m(text);
        INFO(text);
        CHECK_THAT(m.error(m.film), ContainsSubstring(part));
    }
}

TEST_CASE("banda sonora: cada sonido va con su plano y se corta con él", "[film]") {
    Movie m("1\n2");
    const auto cues = soundtrack(m.graph, m.film, {});
    REQUIRE(cues.size() == 3);
    CHECK(cues[0].start == Approx(0.5));
    CHECK(cues[0].seconds == Approx(0.5));
    CHECK(cues[1].start == Approx(1.5));
    CHECK(cues[1].seconds == Approx(1.5));
    CHECK(cues[2].start == Approx(3.5));
    CHECK_THAT(subtitles(cues, 5), ContainsSubstring("2\n00:00:01,500 --> 00:00:03,000\nHola 2\n"));
}

TEST_CASE("película: una escena vista en varios planos continúa, y su sonido no se corta", "[film]") {
    shotNode();
    Bench b;
    const NodeId action = b.add("test_shot", {{"id", 1}});
    const NodeId one = b.add("transform", {}, {action}), two = b.add("transform", {}, {action});
    const NodeId film = b.add("film", {{"shots", std::string("2\n3 desde 2")}}, {one, two});
    CHECK(b.cooker.cook(b.graph, film, {}, {}, 49).geometry->positions()[0].x() == Approx(49));
    const auto cues = soundtrack(b.graph, film, {});
    REQUIRE(cues.size() == 1);
    CHECK(cues[0].start == Approx(0.5));
    CHECK(cues[0].seconds == Approx(4.5));
}

TEST_CASE("habla: la boca viaja con la geometría", "[film]") {
    Mouth m;
    m.amount[Mouth::Round] = 0.7f;
    m.loud = 0.4f;
    m.talking = true;
    Geometry g;
    CHECK_FALSE(Mouth::of(g).talking);
    m.store(g);
    CHECK(Mouth::of(g).amount == m.amount);
    CHECK(Mouth::of(g).loud == 0.4f);
    CHECK(Mouth::of(g).talking);
}
