#include "helpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <map>
#include <numeric>

using namespace ff;
using namespace fftest;
using Catch::Matchers::WithinAbs;

TEST_CASE("geometry: editar una copia no cambia el original", "[geometry]") {
    const Geometry original = unitCube();
    Geometry copy = original;
    copy.editPositions()[0] = Vec3(9, 9, 9);
    copy.prims.edit<int32_t>("piece")[0] = 7;

    CHECK(original.positions()[0] == Vec3(-0.5f, -0.5f, -0.5f));
    CHECK_FALSE(original.prims.has("piece"));
    CHECK(copy.positions()[0] == Vec3(9, 9, 9));
}

TEST_CASE("geometry: copiar comparte los datos hasta que se editan", "[geometry]") {
    const Geometry original = unitCube();
    Geometry copy = original;
    CHECK(&copy.positions() == &original.positions());
    copy.editPositions();
    CHECK(&copy.positions() != &original.positions());
}

TEST_CASE("geometry: unir tablas rellena con ceros lo que falta", "[geometry]") {
    AttributeTable a, b;
    a.resize(2);
    a.edit<float>("heat") = {1.f, 2.f};
    b.resize(1);
    b.edit<int32_t>("piece") = {5};
    a.append(b);

    CHECK(a.size() == 3);
    CHECK(*a.find<float>("heat") == std::vector<float>{1.f, 2.f, 0.f});
    CHECK(*a.find<int32_t>("piece") == std::vector<int32_t>{0, 0, 5});
}

TEST_CASE("geometry: los vectores nuevos empiezan en cero", "[geometry]") {
    AttributeTable t;
    t.resize(3);
    t.edit<Vec3>("v");
    t.resize(200);
    for (const Vec3& v : *t.find<Vec3>("v")) REQUIRE(v == Vec3(0, 0, 0));
}

TEST_CASE("geometry: escoger filas admite huecos", "[geometry]") {
    AttributeTable t;
    t.resize(3);
    t.edit<int32_t>("id") = {10, 11, 12};
    const std::vector<int32_t> rows{2, -1, 0};
    CHECK(*t.gather(rows).find<int32_t>("id") == std::vector<int32_t>{12, 0, 10});
}

TEST_CASE("geometry: añadir otra geometría desplaza sus índices", "[geometry]") {
    Geometry g = unitCube();
    g.append(unitCube(Vec3(3, 0, 0)));
    CHECK(g.pointCount() == 16);
    CHECK(g.primCount() == 12);
    CHECK(g.prim(6)[0] == 8);
    CHECK_THAT(signedVolume(g), WithinAbs(2.0, 1e-6));
}

TEST_CASE("geometry: se rechazan caras con puntos inexistentes", "[geometry]") {
    CHECK_THROWS_AS(Geometry::fromPolygons({Vec3(0, 0, 0)}, {0, 3}, {0, 1, 2}), std::invalid_argument);
    CHECK_THROWS_AS(Geometry::fromPolygons({Vec3(0, 0, 0)}, {0, 3}, {0, 0, -1}), std::invalid_argument);
    CHECK_THROWS_AS(Geometry::fromPolygons({Vec3(0, 0, 0)}, {0, 5}, {0, 0, 0}), std::invalid_argument);
}

TEST_CASE("geometry: un cubo está cerrado y sin una cara deja de estarlo", "[geometry]") {
    const Geometry cube = unitCube();
    CHECK(isClosed(cube));
    CHECK_THAT(signedVolume(cube), WithinAbs(1.0, 1e-6));

    Geometry open = cube;
    std::vector<int32_t> verts(cube.vertices().begin(), cube.vertices().begin() + 20);
    open.setTopology({0, 4, 8, 12, 16, 20}, verts);
    CHECK_FALSE(isClosed(open));
}

TEST_CASE("geometry: una malla vacía no cuenta como cerrada", "[geometry]") {
    CHECK_FALSE(isClosed(Geometry{}));
    CHECK_FALSE(Geometry{}.bounds().valid());
}

TEST_CASE("geometry: las normales de un cubo apuntan hacia fuera", "[geometry]") {
    const Geometry cube = unitCube();
    const auto normals = pointNormals(cube);
    for (size_t i = 0; i < cube.pointCount(); ++i) {
        CHECK_THAT(normals[i].norm(), WithinAbs(1.0, 1e-5));
        CHECK(normals[i].dot(cube.positions()[i]) > 0.5f);
    }
}

TEST_CASE("geometry: se distinguen las partes sueltas", "[geometry]") {
    Geometry g = unitCube();
    g.append(unitCube(Vec3(3, 0, 0)));
    const Pieces pieces = connectedPieces(g);
    CHECK(pieces.count == 2);
    CHECK(pieces.ofPoint[0] == 0);
    CHECK(pieces.ofPoint[8] == 1);
    CHECK(pieces.ofPrim[11] == 1);
}

namespace {

/// Comprueba que los bordes de la triangulación son exactamente los lazos.
void requireBoundaryMatches(const std::vector<std::vector<int>>& loops, const std::vector<Triangle>& tris) {
    std::map<std::pair<int, int>, int> balance;
    auto add = [&](int a, int b, int w) { a < b ? balance[{a, b}] += w : balance[{b, a}] -= w; };
    for (const auto& t : tris)
        for (int k = 0; k < 3; ++k) add(t[k], t[(k + 1) % 3], 1);
    for (const auto& loop : loops)
        for (size_t k = 0; k < loop.size(); ++k) add(loop[k], loop[(k + 1) % loop.size()], -1);
    for (const auto& [edge, n] : balance) REQUIRE(n == 0);
}

std::vector<int> range(int from, int count, bool reversed = false) {
    std::vector<int> r(count);
    std::iota(r.begin(), r.end(), from);
    if (reversed) std::reverse(r.begin(), r.end());
    return r;
}

}  // namespace

TEST_CASE("geometry: triangular conserva los puntos alineados del borde", "[geometry][polygon]") {
    // Cuadrado de lado 4 con un punto en cada unidad: 16 vértices, casi todos alineados.
    std::vector<Vec2d> pts;
    for (int i = 0; i < 4; ++i) pts.emplace_back(i, 0);
    for (int i = 0; i < 4; ++i) pts.emplace_back(4, i);
    for (int i = 0; i < 4; ++i) pts.emplace_back(4 - i, 4);
    for (int i = 0; i < 4; ++i) pts.emplace_back(0, 4 - i);
    const std::vector<std::vector<int>> loops{range(0, 16)};
    const auto tris = triangulateLoops(pts, loops);
    CHECK(tris.size() == 14);
    CHECK_THAT(polygonArea(pts, tris), WithinAbs(16.0, 1e-9));
    requireBoundaryMatches(loops, tris);
    for (const auto& t : tris) CHECK(polygonArea(pts, {t}) > 1e-6);
}

TEST_CASE("geometry: triangular respeta los huecos", "[geometry][polygon]") {
    std::vector<Vec2d> pts{{0, 0}, {10, 0}, {10, 10}, {0, 10}};
    std::vector<std::vector<int>> loops{range(0, 4)};
    for (Vec2d c : {Vec2d(3, 3), Vec2d(7, 3), Vec2d(5, 7)}) {
        const int first = int(pts.size());
        for (int i = 0; i < 12; ++i)
            pts.push_back(c + Vec2d(std::cos(2 * kPi * i / 12), std::sin(2 * kPi * i / 12)));
        loops.push_back(range(first, 12, true));
    }
    const double holeArea = 12 * 0.5 * std::sin(2 * kPi / 12);
    const auto tris = triangulateLoops(pts, loops);
    CHECK_THAT(polygonArea(pts, tris), WithinAbs(100.0 - 3 * holeArea, 1e-9));
    requireBoundaryMatches(loops, tris);
}

TEST_CASE("geometry: triangular separa contornos independientes y anidados", "[geometry][polygon]") {
    auto square = [](std::vector<Vec2d>& pts, Vec2d c, double r) {
        const int first = int(pts.size());
        for (Vec2d d : {Vec2d(-1, -1), Vec2d(1, -1), Vec2d(1, 1), Vec2d(-1, 1)}) pts.push_back(c + r * d);
        return first;
    };
    std::vector<Vec2d> pts;
    std::vector<std::vector<int>> loops;
    loops.push_back(range(square(pts, {0, 0}, 5), 4));
    loops.push_back(range(square(pts, {0, 0}, 3), 4, true));
    loops.push_back(range(square(pts, {0, 0}, 1), 4));  // isla dentro del hueco
    loops.push_back(range(square(pts, {20, 0}, 1), 4));
    const auto tris = triangulateLoops(pts, loops);
    CHECK_THAT(polygonArea(pts, tris), WithinAbs(100.0 - 36.0 + 4.0 + 4.0, 1e-9));
    requireBoundaryMatches(loops, tris);
}

TEST_CASE("geometry: triangular no pierde vértices en lazos degenerados", "[geometry][polygon]") {
    // Puntos repetidos y un lazo de área nula: el borde tiene que cuadrar igual.
    std::vector<Vec2d> pts{{0, 0}, {1, 0}, {1, 0}, {1, 1}, {0, 1}, {0, 1}, {5, 5}, {6, 5}, {7, 5}};
    const std::vector<std::vector<int>> loops{range(0, 6), range(6, 3)};
    const auto tris = triangulateLoops(pts, loops);
    CHECK(tris.size() == 5);
    CHECK_THAT(polygonArea(pts, tris), WithinAbs(1.0, 1e-9));
    requireBoundaryMatches(loops, tris);
}

TEST_CASE("geometry: un cuadrilátero cóncavo o con puntos alineados se parte bien", "[geometry]") {
    const auto smallest = [](std::vector<Vec3> p) {
        const TriMesh m = triangulate(Geometry::fromPolygons(std::move(p), {0, 4}, {0, 1, 2, 3}));
        double area = 1e9;
        for (const auto& t : m.tris)
            area = std::min(area, (m.points[size_t(t[1])] - m.points[size_t(t[0])])
                                      .cross(m.points[size_t(t[2])] - m.points[size_t(t[0])]).z() / 2);
        return area;
    };
    CHECK(smallest({Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(2, 0, 0), Vec3(1, 3, 0)}) > 0.5);    // tres alineados
    CHECK(smallest({Vec3(0, 0, 0), Vec3(4, 0, 0), Vec3(1, 1, 0), Vec3(0, 4, 0)}) > 0.5);    // punta de flecha
    CHECK(smallest({Vec3(4, 0, 0), Vec3(1, 1, 0), Vec3(0, 4, 0), Vec3(0, 0, 0)}) > 0.5);
}
