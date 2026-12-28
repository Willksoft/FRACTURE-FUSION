#include "cook_helpers.h"

#include "ff/look.h"
#include "ff/project_io.h"
#include "ff/script.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cstdlib>
#include <thread>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;

namespace {

struct PythonBench : Bench {
    PythonBench() {
        graph.allowScripts(true);
        if (!pythonVersion().empty()) return;
        if (std::getenv("FF_REQUIRE_PYTHON")) FAIL("Falta Python");
        SKIP("No hay Python en este equipo");
    }
    NodeId code(const std::string& text, std::vector<NodeId> inputs = {}) { return add("python", {{"code", text}}, std::move(inputs)); }
};

}  // namespace

TEST_CASE("python: cambia puntos, atributos y caras", "[python]") {
    PythonBench b;
    const NodeId box = b.add("box");
    const Geometry g = b.geometry(b.code("for i, (x, y, z) in enumerate(geo.points):\n"
                                         "    geo.points[i] = (x, y + 10, z)\n"
                                         "geo.point['peso'] = [i / 2 for i in range(len(geo.points))]\n"
                                         "geo.prim['piece'] = 3\n"
                                         "n = geo.add_point((0, 20, 0))\n"
                                         "geo.add_face([0, 1, n])\n", {box}));
    CHECK(g.pointCount() == 9);
    CHECK(g.primCount() == 7);
    CHECK(g.bounds().min.y() > 8);
    CHECK((*g.points.find<float>("peso"))[3] == 1.5f);
    CHECK((*g.points.find<float>("peso"))[8] == 0);
    CHECK((*g.prims.find<int32_t>("piece"))[5] == 3);
    CHECK((*g.prims.find<int32_t>("piece"))[6] == 0);
    CHECK(b.geometry(box).pointCount() == 8);  // la entrada queda intacta
}

TEST_CASE("python: crea desde cero y usa las dos entradas y sus valores", "[python]") {
    PythonBench b;
    const NodeId id = b.code("geo.clear()\nfor k in range(3): geo.add_point((k * a, len(inputs[1].points), 0))",
                             {b.add("box"), b.add("scatter", {{"count", 5}}, {b.add("box")})});
    b.graph.setParam(id, "a", 2.0);
    const Geometry g = b.geometry(id);
    REQUIRE(g.pointCount() == 3);
    CHECK(g.positions()[2] == Vec3(4, 5, 0));
    CHECK(b.geometry(b.code("geo.add_point((1, 2, 3))")).pointCount() == 1);
}

TEST_CASE("python: el material, la escena y el humo pasan sin cambios", "[python]") {
    PythonBench b;
    const NodeId red = b.add("material", {{"color", Vec3(1, 0, 0)}}, {b.add("box")});
    const NodeId smoke = b.add("smoke", {{"resolution", 16}}, {b.add("sphere")});
    const NodeId scene = b.add("scene", {{"exposure", 2.0}}, {b.add("merge", {}, {red, smoke})});
    const Geometry g = b.geometry(b.code("pass", {scene}));
    CHECK(Materials(g).prim(0).color == Vec3(1, 0, 0));
    CHECK(SceneSettings::of(g).exposure == 2);
    CHECK(g.volumes.size() == 1);
}

TEST_CASE("python: los fallos dicen la línea y no estropean lo siguiente", "[python]") {
    PythonBench b;
    CHECK_THAT(b.error(b.code("x = 1\ny = x / 0")), ContainsSubstring("Línea 2") && ContainsSubstring("ZeroDivisionError"));
    CHECK_THAT(b.error(b.code("a = 1\nfor")), ContainsSubstring("Línea 2") && ContainsSubstring("SyntaxError"));
    CHECK_THAT(b.error(b.code("geo.add_point((0,0,0)); geo.add_face([0, 1, 2])")), ContainsSubstring("punto que no existe"));
    CHECK_THAT(b.error(b.code("geo.add_point((float('nan'),0,0))")), ContainsSubstring("número válido"));
    CHECK_THAT(b.error(b.code("geo = 3")), ContainsSubstring("Geometry"));
    CHECK_THAT(b.error(b.code("import os; os._exit(1)")), ContainsSubstring("se ha cerrado"));
    CHECK_FALSE(b.error(b.code("raise SystemExit")).empty());
    CHECK(b.geometry(b.code("geo.add_point((1, 2, 3))")).pointCount() == 1);
}

TEST_CASE("python: print se ve como aviso y no rompe la conversación", "[python]") {
    PythonBench b;
    CHECK_THAT(b.warning(b.code("print('hola', 3)")), ContainsSubstring("hola 3"));
    CHECK(b.geometry(b.code("import os; os.write(1, b'basura'); geo.add_point((0,0,0))")).pointCount() == 1);
}

TEST_CASE("python: cambia con el fotograma y se repite", "[python]") {
    PythonBench b;
    const NodeId id = b.code("import random\ngeo.add_point((frame, time, random.random()))");
    CHECK(b.graph.dependsOnTime(id));
    CHECK_FALSE(b.graph.dependsOnTime(b.code("pass")));
    const auto at = [&](Cooker& cooker, int f) { return cooker.cook(b.graph, id, {}, {}, f).geometry->positions()[0]; };
    Cooker other;
    const Vec3 p = at(b.cooker, 25);
    CHECK(p.x() == 25);
    CHECK(p.y() == 1);
    CHECK(at(other, 25) == p);
}

TEST_CASE("python: datos mal formados no dañan el programa ni al nodo siguiente", "[python]") {
    PythonBench b;
    const NodeId box = b.add("box");
    CHECK_THAT(b.error(b.code("geo.points.data.extend([1.0] * 8)", {box})), ContainsSubstring("tres números"));
    CHECK(b.geometry(b.code("import array\ngeo.clear(); geo.points = Vectors(array.array('d', [1, 2, 3]))")).positions()[0] == Vec3(1, 2, 3));
    CHECK_THAT(b.warning(b.code("print('a\\udc80')")), ContainsSubstring("a?"));
    CHECK(b.geometry(b.code("from __future__ import annotations\nfrom dataclasses import dataclass\n@dataclass\nclass A:\n    x: int\n"
                            "geo.add_point((A(1).x, 0, 0))")).pointCount() == 1);
}

TEST_CASE("python: los atributos se copian y toman el tipo que espera el programa", "[python]") {
    PythonBench b;
    const Geometry g = b.geometry(b.code("geo.point['rest'] = geo.points\ngeo.points[0] = (9, 9, 9)\ngeo.add_point((0, 0, 0))\n"
                                         "geo.prim['material'] = 1.0\ngeo.prim['emission'] = 5\ngeo.prim['color'] = (1, 0, 0)",
                                         {b.add("box")}));
    CHECK(g.pointCount() == 9);
    CHECK((*g.points.find<Vec3>("rest"))[0] != Vec3(9, 9, 9));
    CHECK(Materials(g).prim(0).emission == 5);
}

TEST_CASE("python: el humo sale de la entrada que se devuelve", "[python]") {
    PythonBench b;
    const NodeId smoke = b.add("smoke", {{"resolution", 16}}, {b.add("sphere")});
    CHECK(b.geometry(b.code("geo = inputs[1]", {kNoNode, smoke})).volumes.size() == 1);
    CHECK(b.geometry(b.code("geo = inputs[1]", {smoke, b.add("box")})).volumes.empty());
}

TEST_CASE("python: el azar de NumPy también se repite y los fotogramas por segundo cuentan", "[python]") {
    PythonBench b;
    const NodeId fps = b.code("geo.add_point((fps, 0, 0))");
    CHECK(b.geometry(fps).positions()[0].x() == 24);
    b.graph.setTimeline({120, 60});
    CHECK(b.geometry(fps).positions()[0].x() == 60);
    const std::string text = "try:\n    import numpy\n    geo.add_point(numpy.random.rand(3))\nexcept ImportError: geo.add_point((0, 0, 0))";
    // El segundo cálculo usa un intérprete nuevo, porque el primero se cierra.
    const Vec3 first = b.geometry(b.code(text)).positions()[0];
    b.error(b.code("import os; os._exit(1)"));
    CHECK(b.geometry(b.code(text + "\n")).positions()[0] == first);
}

TEST_CASE("python: un código que no acaba se puede parar", "[python]") {
    PythonBench b;
    std::stop_source stop;
    std::jthread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        stop.request_stop();
    });
    const NodeId id = b.code("while True: pass");
    CHECK(b.cooker.cook(b.graph, id, {}, stop.get_token()).cancelled);
    CHECK(b.geometry(b.code("geo.add_point((1, 2, 3))")).pointCount() == 1);
}

TEST_CASE("python: el código de un proyecto ajeno no se ejecuta sin permiso", "[python]") {
    const TempDir dir;
    Bench b;
    const auto mark = dir.path / "marca.txt";
    b.graph.setDisplayNode(b.add("python", {{"code", "open(r'" + mark.string() + "', 'w')"}}));
    b.graph.allowScripts(true);
    saveProject(b.graph, dir.path / "p.ffp");
    const LoadedProject loaded = loadProject(dir.path / "p.ffp");
    CHECK(hasScripts(loaded.graph));
    CHECK_FALSE(loaded.graph.scriptsAllowed());
    const auto r = b.cooker.cook(loaded.graph, loaded.graph.displayNode());
    CHECK_FALSE(r.geometry);
    CHECK_THAT(r.reports.at(loaded.graph.displayNode()).message, ContainsSubstring("permiso"));
    CHECK_FALSE(std::filesystem::exists(mark));
}

TEST_CASE("extensiones: cada archivo es un nodo más", "[python]") {
    PythonBench b;
    const TempDir dir;
    const auto file = dir.write("doblar.py", "NODE = {'id': 'prueba_doblar', 'label': 'Doblar', 'params': [\n"
                                             " {'name': 'k', 'default': 2, 'min': 0, 'max': 5},\n"
                                             " {'name': 'eje', 'type': 'choice', 'choices': ['x', 'y']}]}\n"
                                             "def cook(geo, p):\n"
                                             "    geo.points = [(x * p.k, y, z) for x, y, z in geo.points]\n");
    dir.write("mala.py", "NODE = 3");
    dir.write("rota.py", "def");
    dir.write("repetida.py", "NODE = {'id': 'box'}\ndef cook(geo, p): pass");
    dir.write("leeme.txt", "esto no es un nodo");
    const auto problems = loadExtensions(dir.path);
    CHECK(problems.size() == 3);
    const NodeType* type = Registry::builtin().find("prueba_doblar");
    REQUIRE(type);
    CHECK(type->params.size() == 2);
    b.graph.allowScripts(false);  // las instala el usuario: no necesitan permiso
    const NodeId id = b.add("prueba_doblar", {}, {b.add("box", {{"size", Vec3(1, 1, 1)}})});
    CHECK(b.geometry(id).bounds().size().x() == 2);
    // Al cambiar el archivo, el siguiente cálculo usa el código nuevo.
    dir.write("doblar.py", "def cook(geo, p):\n    geo.points = [(x * 9, y, z) for x, y, z in geo.points]\n");
    CHECK(b.geometry(id).bounds().size().x() == 9);
    CHECK(loadExtensions(dir.path / "no_existe").empty());
}
