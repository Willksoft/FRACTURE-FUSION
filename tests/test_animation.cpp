#include "cook_helpers.h"
#include "test_registry.h"

#include "ff/animation.h"
#include "ff/document.h"
#include "ff/project_io.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace ff;
using namespace fftest;
using Catch::Approx;

namespace {

/// Simulación mínima: suma en cada fotograma la x de su entrada.
struct SumNodes {
    Registry registry;
    int steps = 0, starts = 0;
    SumNodes() {
        registry.add({.id = "clock", .label = "Reloj", .category = "p", .description = "", .inputs = {},
                      .params = {ParamSpec::real("scale", "Escala", 1, 0, 10)},
                      .cook = [](CookContext& c) {
                          return Geometry::fromPoints({Vec3(float(c.frame() * c.getFloat("scale")), 0, 0)});
                      },
                      .externalKey = {}, .usesTime = [](const ParamMap&) { return true; }});
        registry.add({.id = "value", .label = "Valor", .category = "p", .description = "", .inputs = {},
                      .params = {ParamSpec::real("value", "Valor", 1, 0, 10)},
                      .cook = [](CookContext& c) { return Geometry::fromPoints({Vec3(float(c.getFloat("value")), 0, 0)}); },
                      .externalKey = {}});
        struct Sum : Simulation {
            SumNodes* owner;
            std::vector<float> totals;
            void step(CookContext& c) override {
                ++owner->steps;
                totals.push_back(totals.back() + c.input(0).positions()[0].x());
            }
            Geometry result(CookContext& c) const override {
                return Geometry::fromPoints({Vec3(totals.at(size_t(c.frame() - 1)), 0, 0)});
            }
            size_t byteSize() const override { return totals.size() * 4; }
        };
        registry.add({.id = "sum", .label = "Suma", .category = "p", .description = "", .inputs = {{"Entrada"}},
                      .params = {}, .cook = {}, .externalKey = {}, .simulate = [this](CookContext& c) {
                          ++starts;
                          auto s = std::make_unique<Sum>();
                          s->owner = this;
                          s->totals = {c.input(0).positions()[0].x()};
                          return s;
                      }});
    }
};

float xOf(const CookResult& r) { return r.geometry->positions().at(0).x(); }

}  // namespace

TEST_CASE("animación: entre dos claves el valor avanza con suavidad", "[animation]") {
    Bench b;
    const NodeId t = b.add("transform");
    b.graph.setKey(t, "uniform_scale", 11, 1.0);
    b.graph.setKey(t, "uniform_scale", 21, 3.0);
    b.graph.setKey(t, "translate", 1, Vec3(0, 0, 0));
    b.graph.setKey(t, "translate", 3, Vec3(2, 4, 0));
    const auto at = [&](int frame) { return std::get<double>(paramsAt(*b.graph.find(t), frame).at("uniform_scale")); };
    CHECK(at(1) == 1.0);
    CHECK(at(11) == 1.0);
    CHECK(at(16) == Approx(2.0));
    CHECK(at(13) < 1.4);  // arranca despacio
    CHECK(at(21) == 3.0);
    CHECK(at(500) == 3.0);
    CHECK(std::get<Vec3>(paramsAt(*b.graph.find(t), 2).at("translate")).isApprox(Vec3(1, 2, 0)));
}

TEST_CASE("animación: poner, cambiar y quitar claves", "[animation]") {
    Bench b;
    const NodeId t = b.add("transform");
    b.graph.setKey(t, "uniform_scale", 5, 2.0);
    b.graph.setKey(t, "uniform_scale", 5, 4.0);
    REQUIRE(b.graph.find(t)->keys.at("uniform_scale").size() == 1);
    CHECK(std::get<double>(b.graph.find(t)->keys.at("uniform_scale")[0].value) == 4.0);
    CHECK_THROWS(b.graph.setKey(t, "nada", 1, 1.0));
    CHECK_THROWS(b.graph.setKey(b.add("import_obj"), "path", 1, std::string("a")));
    // Al quitar la última clave se conserva el valor que se veía.
    b.graph.removeKey(t, "uniform_scale", 5);
    CHECK(b.graph.find(t)->keys.empty());
    CHECK(std::get<double>(b.graph.find(t)->params.at("uniform_scale")) == 4.0);
}

TEST_CASE("animación: solo se recalcula lo que cambia con el tiempo", "[animation]") {
    Bench b;
    const NodeId box = b.add("box"), t = b.add("transform", {}, {box});
    CHECK_FALSE(b.graph.dependsOnTime(t));
    b.graph.setKey(t, "translate", 1, Vec3(0, 0, 0));
    b.graph.setKey(t, "translate", 11, Vec3(10, 0, 0));
    CHECK(b.graph.dependsOnTime(t));
    CHECK_FALSE(b.graph.dependsOnTime(box));
    const auto first = b.cooker.cook(b.graph, t, {}, {}, 1), last = b.cooker.cook(b.graph, t, {}, {}, 11);
    CHECK(last.geometry->bounds().center().x() == Approx(first.geometry->bounds().center().x() + 10));
    CHECK(last.reports.at(box).cached);
    CHECK_FALSE(last.reports.at(t).cached);
    CHECK(b.cooker.cook(b.graph, t, {}, {}, 1).reports.at(t).cached);
}

TEST_CASE("simulación: avanza fotograma a fotograma y recuerda los anteriores", "[animation]") {
    SumNodes n;
    Graph g(n.registry);
    const NodeId clock = g.addNode("clock"), sum = g.addNode("sum");
    g.connect(clock, sum, 0);
    Cooker cooker;
    CHECK(xOf(cooker.cook(g, sum, {}, {}, 5)) == 15.f);  // 1+2+3+4+5: la entrada de cada fotograma
    CHECK(n.steps == 4);
    CHECK(xOf(cooker.cook(g, sum, {}, {}, 3)) == 6.f);
    CHECK(n.steps == 4);
    const auto r = cooker.cook(g, sum, {}, {}, 6);
    CHECK(xOf(r) == 21.f);
    CHECK(n.steps == 5);
    CHECK(r.simulatedTo == 6);
    CHECK(n.starts == 1);

    g.setParam(clock, "scale", 2.0);
    CHECK(xOf(cooker.cook(g, sum, {}, {}, 2)) == 6.f);
    CHECK(n.starts == 2);
}

TEST_CASE("simulación: al cancelar se conserva lo ya calculado", "[animation]") {
    SumNodes n;
    Graph g(n.registry);
    const NodeId clock = g.addNode("clock"), sum = g.addNode("sum");
    g.connect(clock, sum, 0);
    Cooker cooker;
    cooker.cook(g, sum, {}, {}, 4);
    std::stop_source stop;
    stop.request_stop();
    CHECK(cooker.cook(g, sum, {}, stop.get_token(), 50).cancelled);
    CHECK(xOf(cooker.cook(g, sum, {}, {}, 5)) == 15.f);
    CHECK(n.starts == 1);
    CHECK(n.steps == 4);
}

TEST_CASE("simulación: un valor animado aguas arriba llega a cada paso", "[animation]") {
    SumNodes n;
    Graph g(n.registry);
    const NodeId value = g.addNode("value"), sum = g.addNode("sum");
    g.connect(value, sum, 0);
    g.setKey(value, "value", 1, 1.0);
    g.setKey(value, "value", 2, 3.0);
    Cooker cooker;
    CHECK(xOf(cooker.cook(g, sum, {}, {}, 3)) == 7.f);
}

TEST_CASE("animación: el proyecto guarda claves y línea de tiempo", "[animation]") {
    Bench b;
    TempDir dir;
    const NodeId t = b.add("transform");
    b.graph.setKey(t, "translate", 1, Vec3(0, 0.1f, 0));
    b.graph.setKey(t, "translate", 30, Vec3(5, 0, 0));
    b.graph.setKey(t, "uniform_scale", 7, 2.5);
    b.graph.setTimeline({.last = 90, .fps = 30});
    saveProject(b.graph, dir.path / "a.ffp");
    const auto loaded = loadProject(dir.path / "a.ffp");
    CHECK(loaded.warnings.empty());
    CHECK(loaded.graph == b.graph);
    CHECK(loaded.graph.timeline().fps == 30);
}

TEST_CASE("animación: una línea de tiempo imposible se ajusta", "[animation]") {
    Graph g;
    g.setTimeline({.last = -4, .fps = 0});
    CHECK(g.timeline().last >= 1);
    CHECK(g.timeline().fps >= 1);
}
