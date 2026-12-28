#include "cook_helpers.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <tbb/global_control.h>

using namespace ff;
using namespace fftest;
using Catch::Approx;

namespace {

struct Stage : Bench {
    std::shared_ptr<const Geometry> at(NodeId id, int frame) {
        auto r = cooker.cook(graph, id, {}, {}, frame);
        if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
        return r.geometry;
    }
    /// Muro fracturado y una bola que le llega de frente.
    NodeId wall(double strength, float speed, bool anchor = true) {
        const NodeId box = add("box", {{"size", Vec3(4, 3, 0.4f)}, {"center", Vec3(0, 1.5f, 0)}});
        const NodeId broken = add("voronoi_fracture", {{"pieces", 60}}, {box});
        const NodeId ball = add("sphere", {{"radius", 0.3}, {"center", Vec3(0, 1.5f, 3)}});
        const NodeId thrown = add("set_velocity", {{"velocity", Vec3(0, 0, -speed)}}, {ball});
        const NodeId both = add("merge", {}, {broken, thrown});
        return add("rigid_bodies", {{"strength", strength}, {"anchor", anchor}}, {both});
    }
    /// Cuántas piezas se han movido más de una distancia.
    int moved(NodeId id, int frame, float distance) {
        const auto a = at(id, 1), b = at(id, frame);
        const auto& piece = *a->points.find<int32_t>(attr::piece);
        std::map<int32_t, float> far;
        for (size_t i = 0; i < piece.size(); ++i)
            far[piece[i]] = std::max(far[piece[i]], (a->positions()[i] - b->positions()[i]).norm());
        return int(std::count_if(far.begin(), far.end(), [&](const auto& p) { return p.second > distance; }));
    }
};

}  // namespace

TEST_CASE("simulación: una caja cae como dicta la gravedad y se apoya en el suelo", "[simulation]") {
    Stage s;
    const NodeId box = s.add("box", {{"size", Vec3(1, 1, 1)}, {"center", Vec3(0, 5, 0)}});
    const NodeId sim = s.add("rigid_bodies", {{"bounce", 0.0}}, {box});
    CHECK(s.at(sim, 1)->bounds().center().y() == Approx(5));
    CHECK(s.at(sim, 13)->bounds().center().y() == Approx(5 - 0.5 * 9.81 * 0.25).margin(0.08));
    const auto end = s.at(sim, 72);
    CHECK(end->bounds().min.y() == Approx(0).margin(0.03));
    CHECK(end->bounds().size().isApprox(Vec3(1, 1, 1), 0.02f));
    CHECK(end->points.find<Vec3>(attr::velocity)->front().norm() < 0.05f);
}

TEST_CASE("simulación: las piezas conservan su forma y son las mismas", "[simulation]") {
    Stage s;
    const NodeId box = s.add("box", {{"size", Vec3(2, 2, 2)}, {"center", Vec3(0, 3, 0)}});
    const NodeId broken = s.add("voronoi_fracture", {{"pieces", 25}}, {box});
    const NodeId sim = s.add("rigid_bodies", {}, {broken});
    const auto a = s.at(sim, 1), b = s.at(sim, 60);
    CHECK(a->primCount() == b->primCount());
    CHECK(signedVolume(*b) == Approx(8).epsilon(1e-3));
    CHECK(b->bounds().min.y() > -0.05f);
    CHECK(b->bounds().max.y() < 3.9f);
    CHECK(s.moved(sim, 60, 0.3f) == 25);
}

TEST_CASE("simulación: pegadas caen juntas y un golpe suave no las separa", "[simulation]") {
    Stage s;
    const NodeId box = s.add("box", {{"size", Vec3(2, 2, 2)}, {"center", Vec3(0, 2, 0)}});
    const NodeId broken = s.add("voronoi_fracture", {{"pieces", 25}}, {box});
    const NodeId hard = s.add("rigid_bodies", {{"strength", 1e5}, {"bounce", 0.0}}, {broken});
    CHECK(s.at(hard, 60)->bounds().size().isApprox(Vec3(2, 2, 2), 0.02f));
    const NodeId weak = s.add("rigid_bodies", {{"strength", 0.5}, {"bounce", 0.0}}, {broken});
    CHECK(s.at(weak, 60)->bounds().size().x() > 2.3f);
}

TEST_CASE("simulación: un proyectil abre un agujero en el muro y los cimientos aguantan", "[simulation]") {
    Stage s;
    const NodeId sim = s.wall(5, 25);
    const int loose = s.moved(sim, 48, 0.25f);
    CHECK(loose > 4);    // la bola y varias piezas
    CHECK(loose < 55);   // pero no todo el muro
    // Sin golpe, el muro no se cae solo.
    Stage calm;
    CHECK(calm.moved(calm.wall(5, 0.0f), 48, 0.05f) <= 1);
}

TEST_CASE("simulación: más resistencia rompe menos", "[simulation]") {
    Stage s;
    const int weak = s.moved(s.wall(3, 25), 40, 0.25f), strong = s.moved(s.wall(60, 25), 40, 0.25f);
    CHECK(weak > strong);
}

TEST_CASE("simulación: el resultado se repite con cualquier número de hilos", "[simulation]") {
    Stage a, b;
    const auto first = a.at(a.wall(5, 25), 40);
    const tbb::global_control one(tbb::global_control::max_allowed_parallelism, 1);
    b.at(b.wall(5, 25), 20);
    CHECK(b.at(b.graph.nodes().rbegin()->first, 40)->positions() == first->positions());
}

TEST_CASE("simulación: un obstáculo animado empuja", "[simulation]") {
    Stage s;
    const NodeId box = s.add("box", {{"size", Vec3(1, 1, 1)}, {"center", Vec3(0, 0.5f, 0)}});
    const NodeId ram = s.add("box", {{"size", Vec3(1, 1, 1)}, {"center", Vec3(-3, 0.6f, 0)}});
    const NodeId push = s.add("transform", {}, {ram});
    s.graph.setKey(push, "translate", 1, Vec3(0, 0, 0));
    s.graph.setKey(push, "translate", 25, Vec3(3, 0, 0));
    const NodeId sim = s.add("rigid_bodies", {}, {box, push});
    CHECK(s.at(sim, 60)->bounds().center().x() > 0.9f);
}

TEST_CASE("simulación: espera al fotograma de inicio", "[simulation]") {
    Stage s;
    const NodeId box = s.add("box", {{"center", Vec3(0, 5, 0)}});
    const NodeId sim = s.add("rigid_bodies", {{"start_frame", 10}}, {box});
    CHECK(s.at(sim, 10)->positions() == s.at(sim, 1)->positions());
    CHECK(s.at(sim, 20)->bounds().center().y() < 4.8f);
}

TEST_CASE("simulación: entradas extrañas no la rompen", "[simulation]") {
    Stage s;
    const NodeId grid = s.add("grid");
    CHECK_NOTHROW(s.at(s.add("rigid_bodies", {{"strength", 5.0}}, {grid}), 10));
    const NodeId points = s.add("scatter", {}, {s.add("box")});
    CHECK_NOTHROW(s.at(s.add("rigid_bodies", {}, {points}), 10));
    const NodeId empty = s.add("merge");
    CHECK_FALSE(s.error(s.add("rigid_bodies", {}, {empty})).empty());
    const NodeId sunk = s.add("rigid_bodies", {}, {s.add("box", {{"size", Vec3(2, 2, 2)}, {"center", Vec3(0, 0, 0)}})});
    CHECK_FALSE(s.warning(sunk).empty());
}
