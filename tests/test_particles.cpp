#include "cook_helpers.h"

#include "ff/bvh.h"
#include "ff/mesh_ops.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <random>

using namespace ff;
using namespace fftest;
using Catch::Approx;

namespace {
Geometry at(Bench& b, NodeId id, int frame) {
    const auto r = b.cooker.cook(b.graph, id, {}, {}, frame);
    if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
    return *r.geometry;
}
}  // namespace

TEST_CASE("rayos: el árbol da el mismo choque que probar todos los triángulos", "[particles]") {
    std::mt19937 random(3);
    std::uniform_real_distribution<float> unit(-1, 1);
    const auto v = [&] { return Vec3(unit(random), unit(random), unit(random)); };
    std::vector<Vec3> points;
    std::vector<std::array<int, 3>> tris;
    for (int i = 0; i < 700; ++i) {
        const Vec3 c = v() * 3;
        for (int k = 0; k < 3; ++k) points.push_back(c + v() * 0.4f);
        tris.push_back({3 * i, 3 * i + 1, 3 * i + 2});
    }
    const Bvh all(points, tris);
    std::vector<Bvh> single;
    for (const auto& t : tris) single.emplace_back(points, std::vector{t});
    int hits = 0;
    for (int i = 0; i < 400; ++i) {
        Ray ray{v() * 4, v().normalized()};
        if (i % 4 == 0) ray.direction = Vec3::Unit(i / 4 % 3);  // paralelos a las cajas
        RayHit best;
        for (size_t t = 0; t < single.size(); ++t)
            if (const auto h = single[t].closest(ray); h && h.t < best.t) best = {h.t, int32_t(t), h.u, h.v};
        const auto found = all.closest(ray);
        REQUIRE(bool(found) == bool(best));
        REQUIRE(all.blocked(ray) == bool(best));
        if (!best) continue;
        ++hits;
        CHECK(found.triangle == best.triangle);
        CHECK(found.t == best.t);
    }
    CHECK(hits > 50);
    CHECK_FALSE(Bvh().closest({}));
}

TEST_CASE("partículas: salen a su ritmo y mueren", "[particles]") {
    Bench b;
    const NodeId box = b.add("box", {{"center", Vec3(0, 50, 0)}});
    const NodeId p = b.add("particles", {{"rate", 2400.0}, {"life", 0.5}, {"variation", 0.0}, {"duration", 24}}, {box});
    CHECK(at(b, p, 1).pointCount() == 100);
    CHECK(at(b, p, 5).pointCount() == 500);
    CHECK(at(b, p, 24).pointCount() == 1200);  // medio segundo de emisión
    CHECK(at(b, p, 60).pointCount() == 0);
    CHECK(at(b, p, 5).points.find<float>(attr::size)->size() == 500);
}

TEST_CASE("partículas: caen y no atraviesan el suelo ni los obstáculos", "[particles]") {
    Bench b;
    const NodeId source = b.add("box", {{"size", Vec3(0.5f, 0.1f, 0.5f)}, {"center", Vec3(0, 4, 0)}});
    const NodeId table = b.add("box", {{"size", Vec3(3, 0.2f, 3)}, {"center", Vec3(0, 2, 0)}});
    const NodeId p = b.add("particles", {{"rate", 0.0}, {"burst", 500}, {"life", 100.0}, {"spread", 0.1}, {"outward", 0.0},
                                         {"bounce", 0.0}, {"friction", 1.0}, {"velocity", Vec3(0, -40, 0)}}, {source, table});
    CHECK(at(b, p, 40).bounds().min.y() > 2.09f);
    b.graph.disconnect(p, 1);
    const Geometry fallen = at(b, p, 60);
    CHECK(fallen.bounds().min.y() >= 0);
    CHECK(fallen.bounds().max.y() < 0.1f);
}

TEST_CASE("partículas: el resultado se repite", "[particles]") {
    Bench a, b;
    std::vector<Vec3> first;
    for (Bench* bench : {&a, &b}) {
        const NodeId p = bench->add("particles", {{"turbulence", 3.0}}, {bench->add("sphere")});
        const auto positions = at(*bench, p, 20).positions();
        if (first.empty()) first = positions;
        else CHECK(positions == first);
    }
}

TEST_CASE("partículas: solo salen de los cortes que se mueven", "[particles]") {
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(2, 2, 2)}, {"center", Vec3(0, 6, 0)}});
    const NodeId broken = b.add("voronoi_fracture", {{"pieces", 12}}, {box});
    const NodeId fall = b.add("rigid_bodies", {{"start_frame", 10}}, {broken});
    const NodeId dust = b.add("particles", {{"where", std::string("cuts")}, {"min_speed", 1.0}}, {fall});
    CHECK(at(b, dust, 10).pointCount() == 0);
    CHECK(at(b, dust, 24).pointCount() > 100);
    const NodeId whole = b.add("particles", {{"where", std::string("cuts")}}, {box});
    CHECK(at(b, whole, 5).pointCount() == 0);
}

TEST_CASE("copiar en puntos: una copia entera y suelta en cada uno", "[particles]") {
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(2, 2, 2)}, {"center", Vec3(9, 9, 9)}});
    const NodeId points = b.add("scatter", {{"count", 30}}, {b.add("sphere", {{"radius", 5.0}})});
    const Geometry g = b.geometry(b.add("copy_to_points", {{"scale", 0.1}}, {box, points}));
    CHECK(g.pointCount() == 30 * 8);
    CHECK(isClosed(g));
    CHECK(signedVolume(g) == Approx(30 * 0.008).epsilon(1e-3));
    CHECK(connectedPieces(g).count == 30);
    CHECK(g.bounds().max.norm() < 9);
    const NodeId p = b.add("particles", {{"size", 0.2}, {"variation", 0.0}, {"shrink", 0.0}}, {box});
    const Geometry stones = at(b, b.add("copy_to_points", {{"random_turn", false}}, {box, p}), 1);
    CHECK((stones.positions()[7] - stones.positions()[0]).cwiseAbs().maxCoeff() == Approx(0.2).epsilon(1e-3));
}
