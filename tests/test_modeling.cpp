#include "cook_helpers.h"

#include "ff/nearest.h"

#include <set>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

TEST_CASE("modelado: cilindro, cono y rosquilla están cerrados y miden lo justo", "[modeling]") {
    Bench b;
    const auto tube = b.geometry(b.add("cylinder", {{"radius", 1.0}, {"top_radius", 1.0}, {"height", 2.0}, {"segments", 200}, {"rings", 3}}));
    CHECK(isClosed(tube));
    CHECK_THAT(signedVolume(tube), WithinRel(2 * kPi, 1e-3));
    const auto cone = b.geometry(b.add("cylinder", {{"radius", 1.0}, {"top_radius", 0.0}, {"height", 3.0}, {"segments", 200}}));
    CHECK(isClosed(cone));
    CHECK_THAT(signedVolume(cone), WithinRel(kPi, 1e-3));
    CHECK(b.geometry(b.add("cylinder", {{"caps", false}})).primCount() == 32);
    const auto ring = b.geometry(b.add("torus", {{"radius", 1.0}, {"thickness", 0.25}, {"segments", 200}, {"sides", 100}}));
    CHECK(isClosed(ring));
    CHECK_THAT(signedVolume(ring), WithinRel(2 * kPi * kPi * 0.0625, 2e-3));
}

TEST_CASE("modelado: extruir cara a cara deja la malla cerrada", "[modeling]") {
    Bench b;
    const auto g = b.geometry(b.add("extrude", {{"distance", 1.0}, {"inset", 0.0}}, {b.add("box")}));
    CHECK(isClosed(g));
    CHECK_THAT(signedVolume(g), WithinRel(7.0, 1e-5));
    CHECK(g.primCount() == 6 * 5);
    const auto one = b.geometry(b.add("extrude", {{"distance", 1.0}, {"inset", 0.5}, {"faces", "@N.y > 0.5"}}, {b.add("box")}));
    CHECK(isClosed(one));
    // Tronco de pirámide con la tapa a la mitad.
    CHECK_THAT(signedVolume(one), WithinRel(1 + (1 + 0.25 + 0.5) / 3, 1e-5));
}

TEST_CASE("modelado: extruir todo junto da grosor a una superficie abierta", "[modeling]") {
    Bench b;
    const NodeId grid = b.add("grid", {{"size_x", 2.0}, {"size_z", 3.0}, {"columns", 5}, {"rows", 4}});
    const auto slab = b.geometry(b.add("extrude", {{"mode", "together"}, {"distance", 0.5}}, {grid}));
    CHECK(isClosed(slab));
    CHECK_THAT(signedVolume(slab), WithinRel(3.0, 1e-5));
    const auto sunk = b.geometry(b.add("extrude", {{"mode", "together"}, {"distance", -0.5}}, {grid}));
    CHECK(isClosed(sunk));
    CHECK_THAT(signedVolume(sunk), WithinRel(3.0, 1e-5));
    const auto bigger = b.geometry(b.add("extrude", {{"mode", "together"}, {"distance", 0.5}}, {b.add("box")}));
    CHECK_THAT(signedVolume(bigger), WithinRel(8.0, 1e-5));
}

TEST_CASE("modelado: subdividir suaviza, conserva el cierre y los atributos", "[modeling]") {
    Bench b;
    const NodeId wood = b.add("material", {}, {b.add("box")});
    const auto g = b.geometry(b.add("subdivide", {{"levels", 3}}, {wood}));
    CHECK(isClosed(g));
    CHECK(g.primCount() == 6 * 64);
    CHECK(signedVolume(g) < 0.75);
    CHECK(signedVolume(g) > 0.3);
    // Primer paso de Catmull-Clark: la esquina de un cubo queda a 5/18 del centro.
    const auto once = b.geometry(b.add("subdivide", {{"levels", 1}}, {wood}));
    CHECK(once.positions()[0].cwiseAbs().isApprox(Vec3::Constant(5.f / 18), 1e-5f));
    CHECK(g.prims.find<int32_t>("material"));
    const auto flat = b.geometry(b.add("subdivide", {{"levels", 2}}, {b.add("grid", {{"columns", 2}, {"rows", 2}})}));
    CHECK(flat.primCount() == 64);
    for (const Vec3& p : flat.positions()) CHECK(std::abs(p.y()) < 1e-6f);
    const auto sharp = b.geometry(b.add("subdivide", {{"levels", 2}, {"smooth", false}}, {b.add("box")}));
    CHECK_THAT(signedVolume(sharp), WithinRel(1.0, 1e-5));
}

TEST_CASE("modelado: retorcer, afilar y doblar", "[modeling]") {
    Bench b;
    const NodeId bar = b.add("box", {{"size", Vec3(0.5f, 4, 0.5f)}, {"divisions", 40}});
    const auto twist = b.geometry(b.add("deform", {{"type", "twist"}, {"angle", 90.0}}, {bar}));
    CHECK_THAT(signedVolume(twist), WithinRel(1.0, 0.01));
    CHECK(twist.bounds().size().y() == 4);
    const auto taper = b.geometry(b.add("deform", {{"type", "taper"}, {"factor", 0.0}}, {bar}));
    CHECK_THAT(signedVolume(taper), WithinRel(1.0 / 3, 0.01));
    const auto bend = b.geometry(b.add("deform", {{"type", "bend"}, {"angle", 180.0}}, {bar}));
    CHECK_THAT(signedVolume(bend), WithinRel(1.0, 0.01));
    CHECK_THAT(bend.bounds().size().x(), WithinAbs(2 * 4 / kPi + 0.5, 0.02));
    const auto none = b.geometry(b.add("deform", {{"type", "bend"}, {"angle", 0.0}}, {bar}));
    CHECK(none.bounds().size().isApprox(Vec3(0.5f, 4, 0.5f)));
}

TEST_CASE("modelado: borrar por condición, al azar y por zona", "[modeling]") {
    Bench b;
    const NodeId grid = b.add("grid", {{"columns", 20}, {"rows", 20}});
    const auto half = b.geometry(b.add("delete", {{"how", "condition"}, {"condition", "@P.x < 0"}}, {grid}));
    CHECK(half.primCount() == 200);
    CHECK(half.pointCount() == 11 * 21);
    CHECK(b.geometry(b.add("delete", {{"how", "condition"}, {"condition", "@P.x < 0"}, {"invert", true}}, {grid})).primCount() == 200);
    const auto some = b.geometry(b.add("delete", {{"how", "random"}, {"amount", 0.25}}, {grid})).primCount();
    CHECK(some > 260);
    CHECK(some < 340);
    CHECK(b.geometry(b.add("delete", {{"how", "box"}, {"center", Vec3(0, 0, 0)}, {"size", Vec3(2, 2, 2)}}, {grid})).primCount() == 300);
    CHECK_THAT(b.error(b.add("delete", {{"condition", "@P.x <"}}, {grid})), ContainsSubstring("Línea 1"));
}

TEST_CASE("modelado: repetir y reflejar", "[modeling]") {
    Bench b;
    const auto row = b.geometry(b.add("repeat", {{"count", 5}, {"translate", Vec3(2, 0, 0)}}, {b.add("box")}));
    CHECK(row.primCount() == 30);
    CHECK(row.bounds().size().isApprox(Vec3(9, 1, 1)));
    CHECK((*row.points.find<int32_t>(attr::piece)).back() == 4);
    const NodeId side = b.add("box", {{"center", Vec3(3, 0, 0)}});
    const auto ring = b.geometry(b.add("repeat", {{"count", 4}, {"translate", Vec3(0, 0, 0)}, {"rotate", Vec3(0, 90, 0)}}, {side}));
    CHECK(ring.bounds().size().isApprox(Vec3(7, 1, 7), 1e-4f));

    const NodeId half = b.add("delete", {{"condition", "@P.x < -0.4"}}, {b.add("box", {{"center", Vec3(0.5f, 0, 0)}})});
    const auto whole = b.geometry(b.add("mirror", {}, {b.add("delete", {{"condition", "@N.x < -0.5"}}, {b.add("box", {{"center", Vec3(0.5f, 0, 0)}})})}));
    CHECK(half != kNoNode);
    CHECK(isClosed(whole));
    CHECK_THAT(signedVolume(whole), WithinRel(2.0, 1e-5));
}

TEST_CASE("modelado: soldar une los puntos que coinciden", "[modeling]") {
    Bench b;
    // Extruir cada cara por separado sin distancia y separarlas deja caras sueltas.
    std::vector<Vec3> p;
    std::vector<int32_t> starts{0}, v;
    const Geometry cube = unitCube();
    for (size_t i = 0; i < cube.primCount(); ++i) {
        for (int32_t k : cube.prim(i)) v.push_back(int32_t(p.size())), p.push_back(cube.positions()[size_t(k)]);
        starts.push_back(int32_t(v.size()));
    }
    const Geometry loose = Geometry::fromPolygons(p, starts, v);
    CHECK_FALSE(isClosed(loose));
    const Geometry joined = welded(loose, 1e-4f);
    CHECK(isClosed(joined));
    CHECK(joined.pointCount() == 8);
    CHECK(welded(joined, 10.f).primCount() == 0);
}

TEST_CASE("modelado: suavizar alisa el ruido sin encoger", "[modeling]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"segments", 60}, {"rings", 30}});
    const NodeId rough = b.add("noise", {{"amplitude", 0.1}, {"frequency", 8.0}}, {ball});
    const auto before = b.geometry(rough), after = b.geometry(b.add("smooth", {{"steps", 20}}, {rough}));
    const auto uneven = [](const Geometry& g) {
        double s = 0;
        for (const Vec3& p : g.positions()) s += std::pow(p.norm() - 1, 2);
        return s;
    };
    CHECK(uneven(after) < 0.5 * uneven(before));
    CHECK_THAT(signedVolume(after), WithinRel(signedVolume(before), 0.05));
}

TEST_CASE("modelado: reducir quita caras y conserva la forma", "[modeling]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"segments", 80}, {"rings", 40}});
    const auto g = b.geometry(b.add("reduce", {{"keep", 0.1}}, {ball}));
    CHECK(isClosed(g));
    CHECK(g.primCount() < 640);
    CHECK(g.primCount() > 500);
    CHECK_THAT(signedVolume(g), WithinRel(4.0 / 3 * kPi, 0.03));
    // Una caja muy dividida se queda exacta: sus caras son planas.
    const auto box = b.geometry(b.add("reduce", {{"keep", 0.01}}, {b.add("box", {{"divisions", 12}})}));
    CHECK(isClosed(box));
    CHECK_THAT(signedVolume(box), WithinRel(1.0, 1e-3));
    const auto flat = b.geometry(b.add("reduce", {{"keep", 0.05}}, {b.add("grid", {{"columns", 20}, {"rows", 20}})}));
    CHECK(flat.bounds().size().isApprox(Vec3(4, 0, 4), 1e-3f));
}

TEST_CASE("modelado: remallar cierra y funde objetos que se cruzan", "[modeling]") {
    Bench b;
    const NodeId two = b.add("merge", {}, {b.add("box"), b.add("box", {{"center", Vec3(0.5f, 0, 0)}})});
    const auto g = b.geometry(b.add("remesh", {{"resolution", 60}}, {two}));
    CHECK(isClosed(g));
    CHECK(connectedPieces(g).count == 1);
    CHECK_THAT(signedVolume(g), WithinRel(1.5, 0.03));
}

TEST_CASE("cercanía: punto y superficie más próximos", "[modeling]") {
    const Geometry g = torus();
    const Nearest near(g);
    for (const Vec3& p : {Vec3(0, 0, 0), Vec3(2, 1, 0), Vec3(-1, 0.1f, 0.3f), Vec3(5, -4, 2)}) {
        int32_t best = 0;
        for (size_t i = 0; i < g.pointCount(); ++i)
            if ((g.positions()[i] - p).norm() < (g.positions()[size_t(best)] - p).norm()) best = int32_t(i);
        CHECK(near.point(p) == best);
        const auto s = near.surface(p);
        CHECK((s.position - p).norm() <= (g.positions()[size_t(best)] - p).norm());
        CHECK(s.prim >= 0);
        CHECK(near.pointsWithin(p, 1.5f).size() == size_t(std::count_if(g.positions().begin(), g.positions().end(), [&](const Vec3& q) { return (q - p).norm() <= 1.5f; })));
    }
    CHECK(Nearest(Geometry()).point(Vec3::Zero()) == -1);
}

TEST_CASE("modelado: al reflejar, cada trozo suelto tiene su propio número", "[modeling]") {
    Bench b;
    const NodeId broken = b.add("voronoi_fracture", {{"pieces", 5}}, {b.add("box")});
    const auto distinct = [&](double at) {
        const Geometry g = b.geometry(b.add("mirror", {{"position", at}}, {broken}));
        const auto& points = *g.points.find<int32_t>(attr::piece);
        const auto& faces = *g.prims.find<int32_t>(attr::piece);
        for (size_t f = 0; f < g.primCount(); ++f)
            for (int32_t v : g.prim(f)) REQUIRE(points[size_t(v)] == faces[f]);
        return std::set<int32_t>(points.begin(), points.end()).size();
    };
    CHECK(distinct(2) == 10);
    // Lo que toca el plano se une con su reflejo y sigue siendo una sola pieza.
    CHECK(distinct(0.5) < 10);
    CHECK(distinct(0.5) >= 5);
}
