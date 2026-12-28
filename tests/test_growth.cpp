#include "cook_helpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinRel;

TEST_CASE("booleana: unir, restar e intersecar cajas da el volumen exacto", "[growth]") {
    Bench b;
    const NodeId one = b.add("box"), two = b.add("box", {{"center", Vec3(0.5f, 0.5f, 0.5f)}});
    const auto make = [&](const char* op) { return b.geometry(b.add("boolean", {{"operation", op}}, {one, two})); };
    for (const auto& [op, volume] : {std::pair{"union", 1.875}, {"subtract", 0.875}, {"intersect", 0.125}}) {
        INFO(op);
        const Geometry g = make(op);
        CHECK(isClosed(g));
        CHECK_THAT(signedVolume(g), WithinRel(volume, 1e-5));
    }
    const Geometry cut = make("subtract");
    const auto& inside = *cut.prims.find<int32_t>(attr::inside);
    CHECK(std::count(inside.begin(), inside.end(), 1) > 0);
    CHECK(std::count(inside.begin(), inside.end(), 0) > 0);
}

TEST_CASE("booleana: funciona con caras que coinciden, formas curvas y materiales", "[growth]") {
    Bench b;
    const NodeId wood = b.add("material", {{"color", Vec3(1, 0, 0)}}, {b.add("box")});
    const NodeId tube = b.add("cylinder", {{"radius", 0.25}, {"top_radius", 0.25}, {"height", 1.0}, {"segments", 64}});
    const Geometry g = b.geometry(b.add("boolean", {{"operation", "subtract"}}, {wood, tube}));
    CHECK(isClosed(g));
    CHECK_THAT(signedVolume(g), WithinRel(1 - 0.5 * 64 * 0.0625 * std::sin(2 * kPi / 64), 1e-4));
    CHECK((*g.prims.find<Vec3>(attr::color))[0] == Vec3(1, 0, 0));
    CHECK_THAT(b.error(b.add("boolean", {}, {b.add("grid"), wood})), ContainsSubstring("cerrad"));
}

TEST_CASE("curvas: barrer da tubos cerrados con la longitud pedida", "[growth]") {
    Bench b;
    const NodeId ring = b.add("curve", {{"shape", "circle"}, {"radius", 1.0}, {"points", 200}});
    const Geometry torus = b.geometry(b.add("sweep", {{"radius", 0.1}, {"sides", 64}}, {ring}));
    CHECK(isClosed(torus));
    CHECK_THAT(signedVolume(torus), WithinRel(2 * kPi * kPi * 0.01, 0.01));
    const NodeId line = b.add("curve", {{"shape", "points"}, {"path", "0 0 0\n0 2 0"}, {"smooth", false}});
    const Geometry rod = b.geometry(b.add("sweep", {{"radius", 0.1}, {"sides", 4}}, {line}));
    CHECK(isClosed(rod));
    CHECK_THAT(signedVolume(rod), WithinRel(2 * 0.02, 1e-4));
    const NodeId spiral = b.add("curve", {{"shape", "spiral"}, {"turns", 3.0}, {"height", 2.0}, {"points", 100}});
    const Geometry spring = b.geometry(b.add("sweep", {{"radius", 0.05}}, {spiral}));
    CHECK(isClosed(spring));
    CHECK(signedVolume(spring) > 0);
    CHECK_THAT(b.error(b.add("curve", {{"shape", "points"}, {"path", "0 0 0\n1 dos 3"}})), ContainsSubstring("Línea 2"));
}

TEST_CASE("curvas: las aristas de una caja se vuelven barras", "[growth]") {
    Bench b;
    const NodeId edges = b.add("edges_to_curves", {}, {b.add("box")});
    CHECK(b.geometry(edges).pointCount() == 24);
    const Geometry frame = b.geometry(b.add("sweep", {{"radius", 0.02}, {"sides", 6}}, {edges}));
    CHECK(isClosed(frame));
    CHECK(connectedPieces(frame).count == 12);
}

TEST_CASE("crecer: la hierba nace en la superficie y se repite", "[growth]") {
    Bench b;
    const NodeId ground = b.add("grid");
    const NodeId grass = b.add("grow", {{"count", 500}, {"segments", 4}, {"length", 0.5}, {"variation", 0.0}, {"noise", 0.0}, {"gravity", 0.0}}, {ground});
    const Geometry g = b.geometry(grass);
    CHECK(g.pointCount() == 2500);
    CHECK_THAT(g.bounds().max.y(), WithinRel(0.5, 1e-3));
    const Geometry blades = b.geometry(b.add("sweep", {{"sides", 2}}, {grass}));
    CHECK(blades.primCount() == 2000);
    Bench other;
    CHECK(other.geometry(other.add("grow", {{"count", 500}}, {other.add("grid")})).positions() ==
          b.geometry(b.add("grow", {{"count", 500}}, {ground})).positions());
}

TEST_CASE("árbol: las reglas hacen crecer ramas y hojas", "[growth]") {
    Bench b;
    const NodeId tree = b.add("lsystem", {{"axiom", "F"}, {"rules", "F = F[+F]F"}, {"iterations", 2}, {"step", 1.0}, {"variation", 0.0}});
    const Geometry g = b.geometry(tree);
    // F -> F[+F]F -> cada F otra vez: 9 tramos.
    CHECK(g.pointCount() > 9);
    CHECK(isClosed(b.geometry(b.add("sweep", {}, {tree}))));
    const Geometry leaves = b.geometry(b.add("lsystem", {{"output", "leaves"}}));
    CHECK(leaves.pointCount() > 10);
    CHECK_THAT(b.error(b.add("lsystem", {{"axiom", "F"}, {"rules", "F = FFFFFFFF"}, {"iterations", 12}})), ContainsSubstring("demasiado"));
    CHECK_THAT(b.error(b.add("lsystem", {{"axiom", "F]"}})), ContainsSubstring("]"));
}

TEST_CASE("terreno: respeta el tamaño, se repite y la erosión lo desgasta", "[growth]") {
    Bench b;
    const NodeId raw = b.add("terrain", {{"resolution", 128}, {"erosion", 0.0}, {"size", 100.0}, {"height", 20.0}});
    const Geometry g = b.geometry(raw);
    CHECK(g.primCount() == 128 * 128);
    CHECK_THAT(g.bounds().size().x(), WithinRel(100.0, 1e-5));
    CHECK(g.bounds().size().y() <= 20.01f);
    CHECK(g.bounds().size().y() > 10);
    for (const Vec3& n : pointNormals(g)) CHECK(n.y() > 0);
    const NodeId worn = b.add("terrain", {{"resolution", 128}, {"erosion", 1.0}, {"size", 100.0}, {"height", 20.0}});
    const Geometry e = b.geometry(worn);
    CHECK(e.positions() != g.positions());
    for (const Vec3& p : e.positions()) CHECK(p.allFinite());
    // La lluvia redondea: no debe dejar picos sueltos.
    const auto rough = [](const Geometry& t) {
        double sum = 0;
        for (int z = 1; z < 128; ++z)
            for (int x = 1; x < 128; ++x) {
                const auto y = [&](int i, int j) { return double(t.positions()[size_t(j * 129 + i)].y()); };
                sum += std::abs(4 * y(x, z) - y(x - 1, z) - y(x + 1, z) - y(x, z - 1) - y(x, z + 1));
            }
        return sum;
    };
    CHECK(rough(e) < 1.2 * rough(g));
    // El agua arrastra tierra, pero casi toda se queda en el terreno.
    double before = 0, after = 0;
    for (const Vec3& p : g.positions()) before += p.y();
    for (const Vec3& p : e.positions()) after += p.y();
    CHECK_THAT(after, WithinRel(before, 0.15));
    Bench other;
    CHECK(other.geometry(other.add("terrain", {{"resolution", 128}, {"erosion", 1.0}, {"size", 100.0}, {"height", 20.0}})).positions() == e.positions());
}

TEST_CASE("curvas: repetir, unir y reflejar no las empalma entre sí", "[growth]") {
    Bench b;
    const NodeId line = b.add("curve");
    const auto faces = [&](NodeId in) { return b.geometry(b.add("sweep", {{"sides", 8}}, {in})).primCount(); };
    const size_t one = faces(line);
    REQUIRE(one > 0);
    CHECK(faces(b.add("repeat", {{"count", 3}, {"translate", Vec3(3, 0, 0)}}, {line})) == 3 * one);
    CHECK(faces(b.add("merge", {}, {line, b.add("transform", {{"translate", Vec3(3, 0, 0)}}, {line})})) == 2 * one);
    CHECK(faces(b.add("mirror", {{"position", 5.0}}, {line})) == 2 * one);
    CHECK(faces(b.add("copy_to_points", {}, {line, b.add("box")})) == 8 * one);
    CHECK(faces(b.add("merge", {}, {b.add("box"), line})) == one);
    CHECK(faces(b.add("merge", {}, {line, b.add("box")})) == one);
}

TEST_CASE("terreno: la lluvia nunca sale de las alturas que había", "[growth]") {
    Bench b;
    for (const auto& [resolution, rain] : {std::pair{16, 3.0}, {32, 3.0}, {64, 50.0}}) {
        INFO(resolution);
        const auto box = [&, n = resolution](double erosion) {
            return b.geometry(b.add("terrain", {{"resolution", n}, {"erosion", erosion}})).bounds();
        };
        const Bounds before = box(0), after = box(rain);
        CHECK(after.min.y() >= before.min.y() - 1e-3f);
        CHECK(after.max.y() <= before.max.y() + 1e-3f);
        CHECK(after.size().y() > 0.3f * before.size().y());
    }
}

TEST_CASE("booleana: combinar con algo vacío", "[growth]") {
    Bench b;
    const NodeId box = b.add("box"), none = b.add("delete", {{"condition", "1"}}, {b.add("box")});
    const auto faces = [&](const char* op, NodeId x, NodeId y) { return b.geometry(b.add("boolean", {{"operation", op}}, {x, y})).primCount(); };
    CHECK(faces("union", box, none) == 6);
    CHECK(faces("subtract", box, none) == 6);
    CHECK(faces("intersect", box, none) == 0);
    CHECK(faces("union", none, box) == 6);
    CHECK(faces("subtract", none, box) == 0);
    CHECK(faces("intersect", none, box) == 0);
}
