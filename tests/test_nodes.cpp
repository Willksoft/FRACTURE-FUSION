#include "cook_helpers.h"

#include "ff/inside.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <set>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

TEST_CASE("nodes: todos los nodos tienen textos y valores por defecto válidos", "[nodes]") {
    std::set<std::string> ids;
    for (const auto& type : Registry::builtin().types()) {
        INFO(type->id);
        ids.insert(type->id);
        CHECK_FALSE(type->label.empty());
        CHECK_FALSE(type->description.empty());
        CHECK_FALSE(type->category.empty());
        for (const auto& p : type->params) {
            INFO(p.name);
            CHECK_FALSE(p.label.empty());
            CHECK(p.sanitize(p.defaultValue) == p.defaultValue);
        }
    }
    for (const char* id : {"box", "sphere", "grid", "import_obj", "transform", "noise", "scatter", "explode",
                           "merge", "export_obj"})
        CHECK(ids.contains(id));
}

TEST_CASE("nodes: la caja está cerrada y mide lo pedido", "[nodes]") {
    Bench b;
    const auto plain = b.geometry(b.add("box"));
    CHECK(plain.pointCount() == 8);
    CHECK(plain.primCount() == 6);
    const auto g = b.geometry(b.add("box", {{"size", Vec3(2, 3, 4)}, {"center", Vec3(5, 0, 0)}, {"divisions", 5}}));
    CHECK(isClosed(g));
    CHECK(g.pointCount() == 6 * 25 + 2);
    CHECK_THAT(signedVolume(g), WithinRel(24.0, 1e-5));
    CHECK(g.bounds().center().isApprox(Vec3(5, 0, 0)));
}

TEST_CASE("nodes: la esfera está cerrada y se acerca al volumen real", "[nodes]") {
    Bench b;
    const auto g = b.geometry(b.add("sphere", {{"radius", 2.0}, {"segments", 96}, {"rings", 48}}));
    CHECK(isClosed(g));
    CHECK_THAT(signedVolume(g), WithinRel(4.0 / 3.0 * kPi * 8.0, 0.01));
}

TEST_CASE("nodes: la rejilla mira hacia arriba y está abierta", "[nodes]") {
    Bench b;
    const auto g = b.geometry(b.add("grid", {{"size_x", 4.0}, {"size_z", 2.0}, {"columns", 4}, {"rows", 2}}));
    CHECK(g.primCount() == 8);
    CHECK_FALSE(isClosed(g));
    for (const Vec3& n : pointNormals(g)) CHECK(n.y() > 0.99f);
    CHECK(g.bounds().size().isApprox(Vec3(4, 0, 2)));
}

TEST_CASE("nodes: transformar escala, gira y mueve en ese orden", "[nodes]") {
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(2, 1, 1)}});
    const auto g = b.geometry(b.add("transform",
        {{"scale", Vec3(2, 1, 1)}, {"rotate", Vec3(0, 0, 90)}, {"translate", Vec3(10, 0, 0)}}, {box}));
    CHECK(g.bounds().size().isApprox(Vec3(1, 4, 1), 1e-4f));
    CHECK(g.bounds().center().isApprox(Vec3(10, 0, 0), 1e-4f));
}

TEST_CASE("nodes: reflejar un objeto no lo vuelve del revés", "[nodes]") {
    Bench b;
    const auto g = b.geometry(b.add("transform", {{"scale", Vec3(-1, 1, 1)}}, {b.add("box")}));
    CHECK_THAT(signedVolume(g), WithinAbs(1.0, 1e-5));
}

TEST_CASE("nodes: el ruido respeta amplitud, semilla y cierre", "[nodes]") {
    Bench b;
    const NodeId ball = b.add("sphere");
    const auto original = b.geometry(ball);
    const auto noisy = [&](double amplitude, int seed) {
        return b.geometry(b.add("noise", {{"amplitude", amplitude}, {"seed", seed}}, {ball}));
    };
    CHECK(noisy(0.0, 1).positions() == original.positions());
    CHECK(noisy(0.3, 1).positions() == noisy(0.3, 1).positions());
    CHECK(noisy(0.3, 1).positions() != noisy(0.3, 2).positions());

    const auto g = noisy(0.3, 1);
    CHECK(isClosed(g));
    float most = 0;
    for (size_t i = 0; i < g.pointCount(); ++i)
        most = std::max(most, (g.positions()[i] - original.positions()[i]).norm());
    CHECK(most > 0.05f);
    CHECK(most <= 0.3f * 1.01f);
}

TEST_CASE("nodes: los puntos dispersados en el volumen caen dentro", "[nodes]") {
    Bench b;
    const Geometry shape = torus();
    const InsideTester inside(triangulate(shape));
    CHECK(inside.contains(Vec3d(1, 0, 0.01)));
    CHECK_FALSE(inside.contains(Vec3d(0, 0, 0)));  // el agujero del toro
    CHECK_FALSE(inside.contains(Vec3d(1, 2, 0)));

    const NodeId ball = b.add("sphere");
    const auto g = b.geometry(b.add("scatter", {{"count", 500}, {"mode", std::string("volume")}}, {ball}));
    CHECK(g.pointCount() == 500);
    CHECK(g.primCount() == 0);
    for (const Vec3& p : g.positions()) CHECK(p.norm() < 1.0f);
}

TEST_CASE("nodes: los puntos dispersados en la superficie la tocan", "[nodes]") {
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(2, 2, 2)}});
    const auto g = b.geometry(b.add("scatter", {{"count", 600}, {"mode", std::string("surface")}}, {box}));
    int onTop = 0;
    for (const Vec3& p : g.positions()) {
        CHECK_THAT(p.cwiseAbs().maxCoeff(), WithinAbs(1.0, 1e-5));
        onTop += p.y() > 0.9999f;
    }
    CHECK(onTop > 60);  // reparto por área: unos 100 en cada cara
    CHECK(onTop < 140);
}

TEST_CASE("nodes: comprobar si un punto está dentro acierta también sobre aristas y vértices", "[nodes]") {
    // La vertical de estos puntos pasa justo por vértices y diagonales del cubo.
    const InsideTester inside(triangulate(unitCube()));
    for (double x : {-0.25, 0.0, 0.25})
        for (double y : {-0.25, 0.0, 0.25}) {
            CHECK(inside.contains(Vec3d(x, y, 0)));
            CHECK_FALSE(inside.contains(Vec3d(x, y, 0.75)));
            CHECK_FALSE(inside.contains(Vec3d(x, y, -0.75)));
        }
}

TEST_CASE("nodes: dispersar en el volumen de una malla abierta se explica", "[nodes]") {
    Bench b;
    const NodeId grid = b.add("grid");
    CHECK_THAT(b.error(b.add("scatter", {{"mode", std::string("volume")}}, {grid})), ContainsSubstring("abierta"));
}

TEST_CASE("nodes: unir objetos con piezas no mezcla sus números", "[nodes]") {
    // Las piezas se marcan a mano para no depender de la fractura.
    Registry registry;
    for (const auto& t : Registry::builtin().types()) registry.add(NodeType(*t));
    registry.add({.id = "pieces", .label = "Piezas", .category = "Prueba", .description = {}, .inputs = {},
                  .params = {}, .cook = [](CookContext&) {
                      Geometry g = unitCube();
                      g.append(unitCube(Vec3(3, 0, 0)));
                      const Pieces p = connectedPieces(g);
                      g.points.edit<int32_t>("piece") = p.ofPoint;
                      g.prims.edit<int32_t>("piece") = p.ofPrim;
                      return g;
                  }, .externalKey = {}});
    Graph graph(registry);
    const NodeId a = graph.addNode("pieces"), box = graph.addNode("box"), c = graph.addNode("pieces"),
                 merge = graph.addNode("merge");
    graph.connect(a, merge, 0);
    graph.connect(box, merge, 1);
    graph.connect(c, merge, 2);
    const auto g = *Cooker().cook(graph, merge).geometry;
    const auto& prims = *g.prims.find<int32_t>("piece");
    const auto& points = *g.points.find<int32_t>("piece");
    CHECK(std::set<int32_t>(prims.begin(), prims.end()) == std::set<int32_t>{0, 1, 2, 3, 4});
    for (size_t i = 0; i < g.primCount(); ++i)
        for (int32_t v : g.prim(i)) CHECK(points[size_t(v)] == prims[i]);
}

TEST_CASE("nodes: unir sin nada conectado da un resultado vacío con aviso", "[nodes]") {
    Bench b;
    const NodeId merge = b.add("merge");
    CHECK_FALSE(b.warning(merge).empty());
    CHECK(b.geometry(merge).pointCount() == 0);
}

TEST_CASE("nodes: separar aleja las piezas del centro sin deformarlas", "[nodes]") {
    Bench b;
    const NodeId l = b.add("box", {{"center", Vec3(-1, 0, 0)}}), r = b.add("box", {{"center", Vec3(1, 0, 0)}});
    const NodeId merge = b.add("merge", {}, {l, r});
    const auto g = b.geometry(b.add("explode", {{"amount", 1.0}}, {merge}));
    CHECK_THAT(signedVolume(g), WithinAbs(2.0, 1e-5));
    CHECK_THAT(g.bounds().size().x(), WithinAbs(5.0, 1e-5));  // centros en ±2
    CHECK(b.geometry(b.add("explode", {{"amount", 0.0}}, {merge})).positions() == b.geometry(merge).positions());
}
