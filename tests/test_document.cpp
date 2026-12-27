#include "cook_helpers.h"

#include "ff/document.h"
#include "ff/obj_io.h"
#include "ff/project_io.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

double amplitude(const Document& d, NodeId id) { return std::get<double>(d.graph().find(id)->params.at("amplitude")); }

std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

struct Edited {
    Document doc;
    NodeId box = 0, noise = 0, fracture = 0;
    Edited() {
        doc.edit("Añadir", [&](Graph& g) { box = g.addNode("box", 10, 20); });
        doc.edit("Añadir", [&](Graph& g) { noise = g.addNode("noise"); });
        doc.edit("Añadir", [&](Graph& g) { fracture = g.addNode("voronoi_fracture"); });
        doc.edit("Conectar", [&](Graph& g) {
            g.connect(box, noise, 0);
            g.connect(noise, fracture, 0);
        });
    }
};

}  // namespace

TEST_CASE("document: arrastrar un control es un solo paso al deshacer", "[document]") {
    Edited e;
    for (int i = 1; i <= 50; ++i)
        e.doc.edit("Cambiar amplitud", [&](Graph& g) { g.setParam(e.noise, "amplitude", 0.01 * i); }, "amplitude");
    e.doc.endStep();
    e.doc.edit("Cambiar amplitud", [&](Graph& g) { g.setParam(e.noise, "amplitude", 1.0); }, "amplitude");
    CHECK(amplitude(e.doc, e.noise) == 1.0);
    e.doc.undo();
    CHECK(amplitude(e.doc, e.noise) == 0.5);
    e.doc.undo();
    CHECK(amplitude(e.doc, e.noise) == 0.2);
    e.doc.redo();
    CHECK(amplitude(e.doc, e.noise) == 0.5);
}

TEST_CASE("document: deshacer un borrado restaura el nodo y sus conexiones", "[document]") {
    Edited e;
    const Graph before = e.doc.graph();
    e.doc.edit("Borrar", [&](Graph& g) { g.removeNode(e.noise); });
    CHECK(e.doc.graph().find(e.fracture)->inputs[0] == kNoNode);
    CHECK(e.doc.undoLabel() == "Borrar");
    e.doc.undo();
    CHECK(e.doc.graph() == before);
    CHECK(e.doc.redoLabel() == "Borrar");
}

TEST_CASE("document: un cambio nuevo descarta lo que se había deshecho", "[document]") {
    Edited e;
    e.doc.undo();
    REQUIRE(e.doc.canRedo());
    e.doc.edit("Mover", [&](Graph& g) { g.setPosition(e.box, 1, 1); });
    CHECK_FALSE(e.doc.canRedo());
}

TEST_CASE("document: un cambio que falla o no cambia nada no deja rastro", "[document]") {
    Edited e;
    const Graph before = e.doc.graph();
    CHECK_THROWS(e.doc.edit("Malo", [&](Graph& g) {
        g.removeNode(e.box);
        g.setParam(e.noise, "no_existe", 1.0);
    }));
    CHECK(e.doc.graph() == before);
    CHECK_FALSE(e.doc.edit("Nada", [&](Graph& g) { g.setPosition(e.box, 10, 20); }));
    CHECK(e.doc.undoLabel() == "Conectar");
}

TEST_CASE("document: sabe si hay cambios sin guardar", "[document]") {
    Edited e;
    CHECK(e.doc.isModified());
    e.doc.markSaved();
    CHECK_FALSE(e.doc.isModified());
    const auto drag = [&](double v) {
        e.doc.edit("x", [&](Graph& g) { g.setParam(e.noise, "amplitude", v); }, "x");
    };
    drag(0.6);
    CHECK(e.doc.isModified());
    e.doc.undo();
    CHECK_FALSE(e.doc.isModified());
    drag(0.7);
    e.doc.markSaved();
    drag(0.8);  // mismo control justo después de guardar: no debe colarse en lo guardado
    CHECK(e.doc.isModified());
    e.doc.undo();
    CHECK_FALSE(e.doc.isModified());
    e.doc.undo();
    drag(0.9);  // el estado guardado ya no se puede recuperar
    CHECK(e.doc.isModified());
    e.doc.undo();
    CHECK(e.doc.isModified());
}

TEST_CASE("document: el historial tiene un límite", "[document]") {
    Edited e;
    for (int i = 0; i < 1200; ++i) e.doc.edit("Mover", [&](Graph& g) { g.setPosition(e.box, float(i), 0); });
    int steps = 0;
    while (e.doc.canUndo()) {
        e.doc.undo();
        ++steps;
    }
    CHECK(steps >= 100);
    CHECK(steps <= 500);
}

TEST_CASE("document: guardar y abrir da el mismo grafo y el mismo resultado", "[document]") {
    TempDir dir;
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(1.1f, 0.3f, 2.7f)}, {"divisions", 4}});
    const NodeId noise = b.add("noise", {{"amplitude", 0.1}, {"direction", std::string("any")}}, {box});
    const NodeId points = b.add("scatter", {{"count", 12}}, {noise});
    const NodeId fracture = b.add("voronoi_fracture", {{"split_islands", false}}, {noise, points});
    const NodeId merge = b.add("merge", {}, {fracture, box, fracture});
    b.graph.setName(merge, "cañón");
    b.graph.setPosition(merge, -12.5f, 300);
    b.graph.setDisplayNode(merge);

    saveProject(b.graph, dir.path / "p.ffp");
    const LoadedProject loaded = loadProject(dir.path / "p.ffp");
    CHECK(loaded.warnings.empty());
    CHECK(loaded.graph == b.graph);
    const auto again = Cooker().cook(loaded.graph, merge).geometry;
    REQUIRE(again);
    CHECK(again->positions() == b.geometry(merge).positions());
}

TEST_CASE("document: un proyecto se puede mover junto con sus archivos", "[document]") {
    TempDir dir;
    std::filesystem::create_directories(dir.path / "uno" / "mallas");
    saveObj(unitCube(), dir.path / "uno" / "mallas" / "cubo.obj");
    Graph g;
    const NodeId import = g.addNode("import_obj");
    const auto utf8 = (dir.path / "uno" / "mallas" / "cubo.obj").u8string();
    g.setParam(import, "path", std::string(utf8.begin(), utf8.end()));
    saveProject(g, dir.path / "uno" / "p.ffp");
    CHECK_THAT(read(dir.path / "uno" / "p.ffp"), ContainsSubstring("\"mallas/cubo.obj\""));

    CHECK(loadProject(dir.path / "uno" / "p.ffp").graph == g);
    std::filesystem::rename(dir.path / "uno", dir.path / "dos");
    const Graph moved = loadProject(dir.path / "dos" / "p.ffp").graph;
    CHECK(Cooker().cook(moved, import, dir.path / "dos").geometry);
}

TEST_CASE("document: los proyectos con problemas dan un mensaje claro", "[document]") {
    TempDir dir;
    const auto failsWith = [&](const std::string& content, const std::string& text) {
        INFO(content);
        CHECK_THROWS_MATCHES(loadProject(dir.write("x.ffp", content)), ProjectError,
                             MessageMatches(ContainsSubstring(text)));
    };
    const std::string head = R"({"format":"fracture-fusion","version":1,"nodes":)";
    CHECK_THROWS_MATCHES(loadProject(dir.path / "nada.ffp"), ProjectError, MessageMatches(ContainsSubstring("nada.ffp")));
    failsWith("", "no es un proyecto");
    failsWith("{\"format\":\"fract", "no es un proyecto");
    failsWith("[1,2,3]", "no es un proyecto");
    failsWith(R"({"format":"otra cosa","version":1,"nodes":[]})", "no es un proyecto");
    failsWith(R"({"format":"fracture-fusion","version":999,"nodes":[]})", "más nueva");
    failsWith(head + "7}", "dañado");
    failsWith(head + R"([{"id":1}]})", "dañado");
    failsWith(head + R"([{"id":1,"type":"teletransporte"}]})", "teletransporte");
    failsWith(head + R"([{"id":1,"type":"box"},{"id":1,"type":"box"}]})", "repetido");
    failsWith(head + R"([{"id":1,"type":"noise","inputs":[2]},{"id":2,"type":"noise","inputs":[1]}]})", "conexión");
    failsWith(head + R"([{"id":1,"type":"noise","inputs":[77]}]})", "conexión");
}

TEST_CASE("document: los valores que no se entienden se avisan y se omiten", "[document]") {
    TempDir dir;
    const auto loaded = loadProject(dir.write("x.ffp",
        R"({"format":"fracture-fusion","version":1,"nodes":[{"id":4,"type":"box","params":)"
        R"({"divisions":"muchas","size":[1,2],"center":[1,2,3],"color":"rojo"}}]})"));
    CHECK(loaded.warnings.size() == 3);
    const Node& box = *loaded.graph.find(4);
    CHECK(std::get<int>(box.params.at("divisions")) == 1);
    CHECK(std::get<Vec3>(box.params.at("center")) == Vec3(1, 2, 3));
}

TEST_CASE("document: si no se puede guardar, el archivo anterior queda intacto", "[document]") {
    TempDir dir;
    Graph g;
    g.addNode("box");
    CHECK_THROWS_AS(saveProject(g, dir.path / "no" / "p.ffp"), ProjectError);
    // Una carpeta con el nombre del destino impide sustituirlo.
    std::filesystem::create_directories(dir.path / "p.ffp" / "dentro");
    CHECK_THROWS_AS(saveProject(g, dir.path / "p.ffp"), ProjectError);
    CHECK(std::filesystem::exists(dir.path / "p.ffp" / "dentro"));
    size_t entries = 0;
    for ([[maybe_unused]] const auto& f : std::filesystem::directory_iterator(dir.path)) ++entries;
    CHECK(entries == 1);  // sin archivos temporales olvidados
}
