#include "cook_helpers.h"

#include <chrono>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <tbb/global_control.h>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

struct Stage : Bench {
    Geometry at(NodeId id, int frame) {
        auto r = cooker.cook(graph, id, {}, {}, frame);
        if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
        return *r.geometry;
    }
    NodeId sheet(float height, int rows = 24, float size = 2) {
        return add("grid", {{"size_x", double(size)}, {"size_z", double(size)}, {"rows", rows}, {"columns", rows}, {"center", Vec3(0, height, 0)}});
    }
};

double longestEdge(const Geometry& g) {
    double longest = 0;
    for (size_t f = 0; f < g.primCount(); ++f) {
        const auto p = g.prim(f);
        for (size_t k = 0; k < p.size(); ++k)
            longest = std::max(longest, double((g.positions()[size_t(p[k])] - g.positions()[size_t(p[(k + 1) % p.size()])]).norm()));
    }
    return longest;
}

}  // namespace

TEST_CASE("tela: cae sobre una bola y la cubre sin atravesarla", "[soft]") {
    Stage s;
    const NodeId ball = s.add("sphere", {{"radius", 0.5}, {"center", Vec3(0, 0.5f, 0)}, {"segments", 32}, {"rings", 24}});
    const NodeId cloth = s.add("cloth", {{"thickness", 0.02}}, {s.sheet(1.3f, 32), ball});
    const Geometry g = s.at(cloth, 60);
    for (const Vec3& p : g.positions()) {
        REQUIRE((p - Vec3(0, 0.5f, 0)).norm() > 0.49f);
        REQUIRE(p.y() > -0.001f);
    }
    CHECK(g.bounds().max.y() == Approx(1.02).margin(0.03));
    CHECK(g.bounds().min.y() < 0.3f);
    CHECK(longestEdge(g) < 1.25 * 2.0 / 32);
    CHECK(g.primCount() == 32 * 32);
}

TEST_CASE("tela: las esquinas sujetas no se mueven y se pueden soltar", "[soft]") {
    Stage s;
    const NodeId cloth = s.add("cloth", {{"pin", "corners"}, {"release_frame", 30}}, {s.sheet(3, 16)});
    const Geometry first = s.at(cloth, 1), held = s.at(cloth, 28), loose = s.at(cloth, 45);
    CHECK((first.positions().front() - held.positions().front()).norm() < 1e-5f);
    CHECK(held.bounds().min.y() < 2.85f);
    CHECK(held.bounds().max.y() == Approx(3));
    CHECK(loose.bounds().max.y() < 2.7f);
}

TEST_CASE("tela: si se estira de más se rompe en trozos", "[soft]") {
    Stage s;
    const NodeId ball = s.add("set_velocity", {{"velocity", Vec3(0, -14, 0)}}, {s.add("sphere", {{"radius", 0.4}, {"center", Vec3(0, 4, 0)}})});
    const NodeId falling = s.add("rigid_bodies", {{"ground", false}}, {ball});
    const auto make = [&](double tear) {
        return s.add("cloth", {{"pin", "corners"}, {"tear", tear}, {"ground", false}}, {s.sheet(3, 20), falling});
    };
    const Geometry whole = s.at(make(0.0), 16), torn = s.at(make(0.3), 16);
    CHECK(whole.pointCount() == 21 * 21);
    CHECK(torn.pointCount() > 21 * 21);
    CHECK(torn.primCount() == whole.primCount());
    for (const Vec3& p : torn.positions()) REQUIRE(p.allFinite());
}

TEST_CASE("tela: inflar una bola la mantiene hinchada y el viento empuja", "[soft]") {
    Stage s;
    const NodeId ball = s.add("sphere", {{"center", Vec3(0, 2, 0)}});
    const double full = signedVolume(s.at(ball, 1));
    CHECK(signedVolume(s.at(s.add("cloth", {{"inflate", 60.0}}, {ball}), 60)) > 0.9 * full);
    CHECK(signedVolume(s.at(s.add("cloth", {}, {ball}), 60)) < 0.8 * full);
    const NodeId flag = s.add("cloth", {{"wind", Vec3(6, 0, 0)}}, {ball});
    CHECK(s.at(flag, 12).bounds().center().x() > 0.05f);
}

TEST_CASE("cuerpo blando: cae, se aplasta y recupera su forma", "[soft]") {
    Stage s;
    const NodeId ball = s.add("sphere", {{"radius", 0.5}, {"center", Vec3(0, 2, 0)}});
    const NodeId soft = s.add("soft_bodies", {{"firmness", 0.54}}, {ball});
    CHECK(s.at(soft, 6).bounds().size().isApprox(Vec3(1, 1, 1), 0.03f));
    float flattest = 1;
    for (int f = 10; f < 30; ++f) flattest = std::min(flattest, s.at(soft, f).bounds().size().y());
    CHECK(flattest < 0.85f);
    const Geometry end = s.at(soft, 120);
    CHECK(end.bounds().min.y() == Approx(0).margin(0.02));
    CHECK(end.bounds().size().y() > flattest + 0.05f);
    CHECK(end.primCount() == s.at(ball, 1).primCount());
}

TEST_CASE("cuerpo blando: los objetos se apoyan unos en otros y chocan con obstáculos", "[soft]") {
    Stage s;
    const NodeId low = s.add("box", {{"center", Vec3(0, 0.55f, 0)}}), high = s.add("box", {{"center", Vec3(0.1f, 1.8f, 0)}});
    const NodeId soft = s.add("soft_bodies", {{"firmness", 0.8}}, {s.add("merge", {}, {low, high})});
    const Geometry g = s.at(soft, 72);
    CHECK(g.bounds().size().y() == Approx(2).margin(0.25));
    const NodeId table = s.add("box", {{"size", Vec3(4, 0.5f, 4)}, {"center", Vec3(0, 1, 0)}});
    const NodeId on = s.add("soft_bodies", {}, {s.add("sphere", {{"radius", 0.4}, {"center", Vec3(0, 2.2f, 0)}}), table});
    CHECK(s.at(on, 72).bounds().min.y() == Approx(1.25).margin(0.04));
    CHECK_THAT(s.error(s.add("soft_bodies", {}, {s.sheet(1)})), ContainsSubstring("cerrad"));
}

TEST_CASE("cuerpo blando: es estable aunque sea muy duro y se calcule con pocos pasos", "[soft]") {
    Stage s;
    const NodeId box = s.add("box", {{"center", Vec3(0, 0.8f, 0)}});
    for (const double firmness : {0.0, 0.5, 1.0, 1.5}) {
        INFO(firmness);
        const Geometry g = s.at(s.add("soft_bodies", {{"firmness", firmness}, {"substeps", 6}}, {box}), 60);
        CHECK(g.bounds().max.y() < 1.05f);
        CHECK(g.bounds().size().y() > (firmness > 0 ? 0.8f : 0.35f));
    }
    // Empezar medio enterrado no lo dispara.
    CHECK(s.at(s.add("soft_bodies", {}, {s.add("sphere", {{"center", Vec3(0, 0.5f, 0)}})}), 10).bounds().max.y() < 3);
}

TEST_CASE("cuerpo blando: con plasticidad se queda deformado", "[soft]") {
    Stage s;
    const NodeId ball = s.add("set_velocity", {{"velocity", Vec3(0, -8, 0)}}, {s.add("sphere", {{"radius", 0.5}, {"center", Vec3(0, 1.5f, 0)}})});
    const auto height = [&](double plastic) {
        return s.at(s.add("soft_bodies", {{"firmness", 0.21}, {"plastic", plastic}}, {ball}), 90).bounds().size().y();
    };
    CHECK(height(1) < height(0) - 0.08f);
}

TEST_CASE("simulación blanda: el resultado no depende del número de núcleos", "[soft]") {
    const auto run = [] {
        Stage s;
        const NodeId ball = s.add("sphere", {{"radius", 0.5}, {"center", Vec3(0, 0.5f, 0)}});
        const Geometry a = s.at(s.add("cloth", {{"tear", 0.5}, {"wind", Vec3(2, 0, 0)}}, {s.sheet(1.2f), ball}), 30);
        return std::pair{a.positions(), s.at(s.add("soft_bodies", {}, {ball}), 20).positions()};
    };
    const auto many = run();
    const tbb::global_control one(tbb::global_control::max_allowed_parallelism, 1);
    CHECK(many == run());
}

TEST_CASE("cuerpos rígidos: lo ligero flota en el agua y lo pesado se hunde", "[soft]") {
    Stage s;
    const NodeId water = s.add("box", {{"size", Vec3(10, 2, 10)}, {"center", Vec3(0, 1, 0)}});
    const NodeId crate = s.add("box", {{"size", Vec3(0.5f, 0.5f, 0.5f)}, {"center", Vec3(0, 2.6f, 0)}});
    const auto height = [&](double density) {
        return s.at(s.add("rigid_bodies", {{"density", density}}, {crate, kNoNode, water}), 144).bounds().center().y();
    };
    // La mitad de densa que el agua: queda medio hundida.
    CHECK(height(500) == Approx(2).margin(0.1));
    CHECK(height(3000) == Approx(0.25).margin(0.05));
}

namespace {
/// Mueve un nodo en línea recta entre dos fotogramas.
NodeId moving(Stage& s, NodeId in, Vec3 from, Vec3 to, int last) {
    const NodeId t = s.add("transform", {{"translate", from}}, {in});
    s.graph.setKey(t, "translate", 1, from);
    s.graph.setKey(t, "translate", last, to);
    return t;
}
}  // namespace

TEST_CASE("tela: una lámina que sube la levanta sin que la atraviese", "[soft]") {
    Stage s;
    const NodeId plate = moving(s, s.sheet(0, 4, 4), Vec3(0, 0.4f, 0), Vec3(0, 1.6f, 0), 25);
    const NodeId cloth = s.add("cloth", {{"ground", false}}, {s.sheet(0.6f, 12, 1), plate});
    CHECK(s.at(cloth, 25).bounds().min.y() > 1.55f);
}

TEST_CASE("simulación: lo que se movió antes de empezar no golpea", "[soft]") {
    Stage s;
    const NodeId wall = moving(s, s.add("box"), Vec3(-5, 0.5f, 0), Vec3(3, 0.5f, 0), 20);
    const NodeId ball = s.add("sphere", {{"radius", 0.4}, {"rings", 8}, {"segments", 12}, {"center", Vec3(0, 0.5f, 0)}});
    for (const char* kind : {"soft_bodies", "rigid_bodies"}) {
        INFO(kind);
        const NodeId sim = s.add(kind, {{"start_frame", 20}}, {ball, wall});
        CHECK(std::abs(s.at(sim, 23).bounds().center().x()) < 0.05f);
    }
    const NodeId flag = s.add("cloth", {{"pin", "corners"}, {"ground", false}, {"start_frame", 20}},
                              {moving(s, s.sheet(3, 8), Vec3(0, 0, 0), Vec3(3, 0, 0), 20)});
    CHECK(s.at(flag, 20).bounds().center().x() == Approx(3).margin(0.01));
    CHECK(s.at(flag, 22).bounds().center().x() == Approx(3).margin(0.05));
}

TEST_CASE("cuerpo blando: muchos objetos no gastan memoria de más", "[soft]") {
    Stage s;
    const NodeId ball = s.add("sphere", {{"radius", 0.4}, {"rings", 16}, {"segments", 32}, {"center", Vec3(0, 1, 0)}});
    const NodeId row = s.add("repeat", {{"count", 400}, {"translate", Vec3(1, 0, 0)}}, {ball});
    const auto start = std::chrono::steady_clock::now();
    CHECK(s.at(s.add("soft_bodies", {{"detail", 1}}, {row}), 1).pointCount() == s.at(row, 1).pointCount());
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3));
}

TEST_CASE("tela: con mucho grosor y malla fina sigue siendo rápida", "[soft]") {
    Stage s;
    const NodeId ball = s.add("sphere", {{"radius", 0.5}, {"rings", 300}, {"segments", 300}, {"center", Vec3(0, 2, 0)}});
    s.at(ball, 1);
    const auto seconds = [&](double thickness) {
        const NodeId cloth = s.add("cloth", {{"thickness", thickness}, {"substeps", 5}}, {ball});
        const auto start = std::chrono::steady_clock::now();
        s.at(cloth, 3);
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    // Se compara con una tela fina en el mismo equipo, que puede ir más o menos cargado.
    // Si cada punto mirase a todos los que tiene a menos del grosor, tardaría muchísimo más.
    const double thin = seconds(0.002);
    CHECK(seconds(0.1) < 6 * thin);
}
