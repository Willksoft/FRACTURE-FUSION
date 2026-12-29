// Pintura a mano sobre la malla y los nodos que la usan.
#include "cook_helpers.h"

#include "ff/paint.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

using namespace ff;
using namespace fftest;

namespace {

/// Un toque sobre la cara de arriba de una rejilla.
Stroke touch(float x, float z, float radius = 0.5f) {
    Stroke s;
    s.radius = radius;
    s.color = Vec3(1, 0, 0);
    s.dabs = {{Vec3(x, 0, z), Vec3::UnitY()}};
    return s;
}

NodeId sheet(Bench& b) { return b.add("grid", {{"columns", 40}, {"rows", 40}}); }

size_t nearestPoint(const Geometry& g, const Vec3& p) {
    const auto& all = g.positions();
    return size_t(std::min_element(all.begin(), all.end(), [&](const Vec3& a, const Vec3& b) { return (a - p).squaredNorm() < (b - p).squaredNorm(); }) - all.begin());
}

}  // namespace

TEST_CASE("Los recorridos del pincel se escriben y se leen igual") {
    Stroke s = touch(0.25f, -1);
    s.dabs.push_back({Vec3(0.5f, 0.125f, -1), Vec3::UnitX()});
    s.erase = true;
    s.mirror = 2;
    s.strength = 0.75f;
    const auto read = parseStrokes(strokeText(s) + strokeText(touch(1, 1)));
    REQUIRE(read.size() == 2);
    CHECK(read[0].erase);
    CHECK(read[0].mirror == 2);
    CHECK(read[0].strength == 0.75f);
    REQUIRE(read[0].dabs.size() == 2);
    CHECK((read[0].dabs[1].place - s.dabs[1].place).norm() < s.radius / 100);
    CHECK((read[0].dabs[1].normal - Vec3::UnitX()).norm() < 0.02f);
    CHECK(parseStrokes("").empty());
    for (const char* bad : {"hola", "+ 1 2", "+ 0 1 1 1 1 1 0 0 0 0 1 0", "+ 1 1 1 1 1 1 0 0 0 0 1", "+w 1 1 1 1 1 1 0 0 0 0 1 0", "+ 1 1 1 1 1 1 0 0 nan 0 1 0"})
        CHECK_THROWS_AS(parseStrokes(bad), CookError);
}

TEST_CASE("El pincel pinta en el centro, se apaga en el borde y no atraviesa la pared") {
    Stroke s = touch(0, 0, 1);
    s.hardness = 0.5f;
    s.dabs.push_back({Vec3(2, 0, 0), Vec3::UnitY()});
    const std::vector<Vec3> places{{0, 0, 0}, {1, 0, 0.4f}, {1, 0, 0.75f}, {1, 0, 1.01f}, {1, -0.01f, 0}, {-0.9f, 0, 0}};
    std::vector<Vec3> normals(places.size(), Vec3::UnitY());
    normals[4] = -Vec3::UnitY();
    auto w = s.weights(places, normals);
    CHECK(w[0] == 1);
    CHECK(w[1] == 1);
    CHECK(std::abs(w[2] - 0.5f) < 1e-4f);
    CHECK(w[3] == 0);
    CHECK(w[4] == 0);
    CHECK((w[5] > 0 && w[5] < 0.2f));
    s.dabs = {{Vec3(2, 0, 0), Vec3::UnitY()}};
    s.mirror = 0;
    w = s.weights({{2, 0, 0}, {-2, 0, 0}, {0, 0, 0}}, std::vector<Vec3>(3, Vec3::UnitY()));
    CHECK(w == std::vector<float>{1, 1, 0});
}

TEST_CASE("La pintura de color se superpone y se borra") {
    Bench b;
    Stroke green = touch(0, 0), rub = touch(0, 0);
    green.color = Vec3(0, 1, 0);
    green.strength = 0.5f;
    rub.erase = true;
    const NodeId paint = b.add("paint", {{"strokes", strokeText(touch(0, 0)) + strokeText(green)}}, {sheet(b)});
    Geometry g = b.geometry(paint);
    const size_t middle = nearestPoint(g, Vec3::Zero()), corner = nearestPoint(g, Vec3(2, 0, 2));
    CHECK((g.points.find<Vec3>(attr::paint)->at(middle) - Vec3(0.5f, 0.5f, 0)).norm() < 1e-5f);
    CHECK(g.points.find<float>(attr::paintAmount)->at(middle) == 1);
    CHECK(g.points.find<float>(attr::paintAmount)->at(corner) == 0);
    b.graph.setParam(paint, "strokes", strokeText(touch(0, 0)) + strokeText(rub));
    g = b.geometry(paint);
    CHECK(g.points.find<float>(attr::paintAmount)->at(middle) == 0);
    CHECK(g.points.find<Vec3>(attr::paint)->at(middle).norm() == 0);
}

TEST_CASE("La pintura sigue en su sitio aunque la malla se mueva o cambie de puntos") {
    Bench b;
    const NodeId grid = sheet(b), paint = b.add("paint", {{"kind", std::string("mask")}, {"strokes", strokeText(touch(1, 1))}}, {grid});
    const NodeId moved = b.add("transform", {{"translate", Vec3(0, 3, 0)}}, {paint});
    const Geometry g = b.geometry(moved);
    // Se apunta a la malla movida y sale el lugar que tenía al pintarla.
    const auto hit = SurfacePicker(g).pick({Vec3(1, 9, 1), Vec3(0, -1, 0)});
    REQUIRE(hit);
    CHECK((hit->dab.place - Vec3(1, 0, 1)).norm() < 1e-4f);
    CHECK((hit->place - Vec3(1, 3, 1)).norm() < 1e-4f);
    CHECK((hit->dab.normal - Vec3::UnitY()).norm() < 1e-4f);
    CHECK_FALSE(SurfacePicker(g).pick({Vec3(9, 9, 9), Vec3(0, -1, 0)}));
    b.graph.setParam(grid, "columns", 90);
    const Geometry finer = b.geometry(paint);
    CHECK(finer.points.find<float>("mask")->at(nearestPoint(finer, Vec3(1, 0, 1))) == 1);
    CHECK(finer.points.find<float>("mask")->at(nearestPoint(finer, Vec3(-1, 0, 1))) == 0);
}

TEST_CASE("El relieve sube, y borrando se hunde") {
    Bench b;
    Stroke down = touch(-1, 0);
    down.erase = true;
    const Geometry g = b.geometry(b.add("paint", {{"kind", std::string("raise")}, {"height", 0.3}, {"strokes", strokeText(touch(1, 0)) + strokeText(down)}}, {sheet(b)}));
    float top = 0, low = 0;
    for (const Vec3& p : g.positions()) top = std::max(top, p.y()), low = std::min(low, p.y());
    CHECK(std::abs(top - 0.3f) < 1e-3f);
    CHECK(std::abs(low + 0.3f) < 1e-3f);
}

TEST_CASE("Ruido, dispersar e hierba actúan solo donde está pintado") {
    Bench b;
    const NodeId paint = b.add("paint", {{"kind", std::string("mask")}, {"hardness", 1.0}, {"strokes", strokeText(touch(1, 1, 0.6f))}}, {sheet(b)});
    const auto inside = [](const Vec3& p) { return (Vec3(p.x(), 0, p.z()) - Vec3(1, 0, 1)).norm() < 0.75f; };
    const Geometry noisy = b.geometry(b.add("noise", {{"masked", true}}, {paint}));
    size_t moved = 0;
    for (const Vec3& p : noisy.positions()) {
        moved += p.y() != 0;
        if (!inside(p)) CHECK(p.y() == 0);
    }
    CHECK(moved > 20);
    const Geometry dots = b.geometry(b.add("scatter", {{"mode", std::string("surface")}, {"count", 500}, {"masked", true}}, {paint}));
    CHECK(dots.pointCount() == 500);
    CHECK(std::all_of(dots.positions().begin(), dots.positions().end(), inside));
    CHECK(b.error(b.add("noise", {{"masked", true}}, {sheet(b)})).find("máscara") != std::string::npos);
    CHECK(b.error(b.add("scatter", {{"mode", std::string("surface")}, {"masked", true}}, {b.add("paint", {{"kind", std::string("mask")}}, {sheet(b)})})).find("nada pintado") != std::string::npos);
}

TEST_CASE("El peso pintado manda sobre el hueso más cercano") {
    Bench b;
    const NodeId mesh = b.add("grid", {{"size_z", 1.0}, {"columns", 40}, {"rows", 4}});
    const std::string points = "-2 0 0\n0 0 0\n2 0 0\n";
    const NodeId bones = b.add("curve", {{"shape", std::string("points")}, {"path", points}, {"smooth", false}});
    const NodeId posed = b.add("bone_rotate", {{"joint", 2}, {"angles", Vec3(0, 0, 90)}}, {bones});
    const NodeId plain = b.add("bone_deform", {}, {mesh, bones, posed});
    // Un trozo del extremo que gira se deja atado al primer hueso.
    const NodeId paint = b.add("paint", {{"kind", std::string("bone")}, {"bone", 1}, {"strokes", strokeText(touch(1.5f, 0, 0.3f))}}, {mesh});
    const NodeId kept = b.add("bone_deform", {}, {paint, bones, posed});
    const Geometry rest = b.geometry(mesh), free = b.geometry(plain), tied = b.geometry(kept);
    const size_t spot = nearestPoint(rest, Vec3(1.5f, 0, 0)), other = nearestPoint(rest, Vec3(0.8f, 0, 0));
    CHECK((free.positions()[spot] - rest.positions()[spot]).norm() > 1);
    CHECK((tied.positions()[spot] - rest.positions()[spot]).norm() < 1e-4f);
    CHECK((tied.positions()[other] - free.positions()[other]).norm() < 1e-6f);
}

TEST_CASE("Pintar avisa si la malla no tiene puntos donde se pinta") {
    Bench b;
    CHECK(b.warning(b.add("paint", {{"strokes", strokeText(touch(0.31f, 0.27f, 0.05f))}}, {b.add("grid", {{"columns", 2}, {"rows", 2}})})).find("Subdividir") != std::string::npos);
    CHECK_FALSE(b.error(b.add("paint", {{"strokes", std::string("esto no es")}}, {sheet(b)})).empty());
}
