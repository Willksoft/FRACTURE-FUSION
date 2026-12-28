#include "cook_helpers.h"

#include "ff/mesh_io.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;
using Catch::Matchers::WithinAbs;

TEST_CASE("obj: guardar y abrir conserva la malla", "[obj]") {
    TempDir dir;
    const Geometry original = torus();
    saveMesh(original, dir.path / "toro.obj");
    const Geometry back = loadMesh(dir.path / "toro.obj", {.weld = false});
    CHECK(back.positions() == original.positions());
    CHECK(back.vertices() == original.vertices());
    CHECK(back.primStarts() == original.primStarts());
}

TEST_CASE("obj: cada pieza se guarda como un objeto aparte", "[obj]") {
    TempDir dir;
    Geometry g = unitCube();
    g.append(unitCube(Vec3(3, 0, 0)));
    const Pieces p = connectedPieces(g);
    g.prims.edit<int32_t>("piece") = p.ofPrim;
    g.prims.edit<int32_t>("inside")[11] = 1;
    saveMesh(g, dir.path / "a.obj");
    std::ifstream file(dir.path / "a.obj");
    std::string line;
    int objects = 0, interior = 0;
    while (std::getline(file, line)) {
        objects += line.starts_with("o ");
        interior += line == "usemtl interior";
    }
    CHECK(objects == 2);
    CHECK(interior == 1);
    CHECK_THAT(signedVolume(loadMesh(dir.path / "a.obj")), WithinAbs(2.0, 1e-5));
}

TEST_CASE("obj: entiende las variantes habituales del formato", "[obj]") {
    TempDir dir;
    const auto path = dir.write("v.obj",
        "# comentario\r\nmtllib x.mtl\r\no cosa\r\n"
        "v 1e-60 0 0 1.0\r\nv +1.5e0 0 0\r\nv 1 1 0 0.5 0.5 0.5\r\nv 0 1 0\r\n"
        "vt 0 0\r\nvn 0 0 1\r\ns off\r\n"
        "f 1/1/1 2/1/1 3/1/1\r\nf 1//1 3//1 4//1\r\nf -4 -3 \\\r\n-2 -1");
    const Geometry g = loadMesh(path);
    CHECK(g.pointCount() == 4);
    REQUIRE(g.primCount() == 3);
    CHECK(g.positions()[1].x() == 1.5f);
    CHECK(g.prim(2).size() == 4);
}

TEST_CASE("obj: soldar puntos repetidos cierra la malla", "[obj]") {
    TempDir dir;
    // Un cubo exportado con cuatro puntos propios por cara.
    const Geometry cube = unitCube();
    std::ostringstream text;
    for (int32_t v : cube.vertices()) {
        const Vec3& p = cube.positions()[size_t(v)];
        text << "v " << p.x() << ' ' << p.y() << ' ' << p.z() << '\n';
    }
    for (int f = 0; f < 6; ++f)
        text << "f " << 4 * f + 1 << ' ' << 4 * f + 2 << ' ' << 4 * f + 3 << ' ' << 4 * f + 4 << '\n';
    const auto path = dir.write("c.obj", text.str());
    CHECK_FALSE(isClosed(loadMesh(path, {.weld = false})));
    const Geometry welded = loadMesh(path);
    CHECK(welded.pointCount() == 8);
    CHECK(isClosed(welded));
}

TEST_CASE("obj: ajustar centra y escala", "[obj]") {
    TempDir dir;
    saveMesh(unitCube(Vec3(100, 0, 0), 50.f), dir.path / "g.obj");
    const Bounds b = loadMesh(dir.path / "g.obj", {.fit = true}).bounds();
    CHECK(b.center().norm() < 1e-4f);
    CHECK_THAT(b.size().maxCoeff(), WithinAbs(2.0, 1e-5));
}

TEST_CASE("obj: los archivos con problemas dicen cuál es", "[obj]") {
    TempDir dir;
    const auto failsWith = [&](const std::string& content, const std::string& text) {
        INFO(content);
        CHECK_THROWS_MATCHES(loadMesh(dir.write("x.obj", content)), CookError, MessageMatches(ContainsSubstring(text)));
    };
    CHECK_THROWS_MATCHES(loadMesh(dir.path / "nada.obj"), CookError, MessageMatches(ContainsSubstring("nada.obj")));
    CHECK_THROWS_AS(loadMesh(dir.path), CookError);  // una carpeta
    failsWith("", "vacío");
    failsWith("hola\nque tal\n", "vacío");
    failsWith("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 9\n", "ínea 4");
    failsWith("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 0\n", "ínea 4");
    failsWith("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 -7\n", "ínea 4");
    failsWith("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 99999999999999\n", "ínea 4");
    failsWith("v 0 0 0\nv 1 cero 0\n", "ínea 2");
    failsWith("v 0 0 0\nv 1 nan 0\n", "ínea 2");
    failsWith("v 0 0\n", "ínea 1");
    failsWith("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2\n", "ínea 4");
    failsWith(std::string("\x00\xff\x13v\x00garbage", 12), "vacío");
}

TEST_CASE("obj: el nodo importar avisa y sigue si el archivo falla", "[obj]") {
    Bench b;
    CHECK_THAT(b.error(b.add("import_obj")), ContainsSubstring("archivo"));
    CHECK_THAT(b.error(b.add("import_obj", {{"path", std::string("/no/existe.obj")}})), ContainsSubstring("existe.obj"));
}

TEST_CASE("obj: el nodo importar vuelve a leer un archivo que ha cambiado", "[obj]") {
    TempDir dir;
    const std::string triangle = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    dir.write("m.obj", triangle);
    Graph graph;
    const NodeId id = graph.addNode("import_obj");
    graph.setParam(id, "path", std::string("m.obj"));  // relativa a la carpeta del proyecto
    Cooker cooker;
    CHECK(cooker.cook(graph, id, dir.path).geometry->primCount() == 1);
    CHECK(cooker.cook(graph, id, dir.path).reports.at(id).cached);
    dir.write("m.obj", triangle + "v 1 1 0\nf 2 4 3\n");
    CHECK(cooker.cook(graph, id, dir.path).geometry->primCount() == 2);
}

TEST_CASE("obj: exportar deja pasar la geometría y no escribe al calcular", "[obj]") {
    TempDir dir;
    Bench b;
    const NodeId box = b.add("box");
    const std::string out = (dir.path / "salida.obj").string();
    const NodeId exp = b.add("export_obj", {{"path", out}}, {box});
    CHECK(b.geometry(exp).primCount() == 6);
    CHECK_FALSE(std::filesystem::exists(out));
    CHECK(Registry::builtin().find("export_obj")->exportsFile);
}

TEST_CASE("obj: no poder escribir se explica", "[obj]") {
    TempDir dir;
    CHECK_THROWS_AS(saveMesh(unitCube(), dir.path / "no" / "existe" / "a.obj"), CookError);
}
