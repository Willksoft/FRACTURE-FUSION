#include "cook_helpers.h"

#include "ff/mesh_ops.h"
#include "ff/volume.h"
#include "fluid/grid.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <tbb/global_control.h>

#include <random>

using namespace ff;
using namespace fftest;
using namespace ff::fluid;
using Catch::Approx;

namespace {

std::shared_ptr<const Geometry> at(Bench& b, NodeId id, int frame) {
    const auto r = b.cooker.cook(b.graph, id, {}, {}, frame);
    if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
    return r.geometry;
}

/// Masa de humo y altura media.
std::pair<double, double> smokeOf(const Geometry& g) {
    double mass = 0, height = 0;
    for (const auto& v : g.volumes)
        for (int k = 0; k < v->size[2]; ++k)
            for (int j = 0; j < v->size[1]; ++j)
                for (int i = 0; i < v->size[0]; ++i) {
                    const double m = v->densityAt(i, j, k) * std::pow(v->voxel, 3);
                    mass += m;
                    height += m * (v->origin.y() + (j + 0.5) * v->voxel);
                }
    return {mass, mass > 0 ? height / mass : 0};
}

}  // namespace

TEST_CASE("fluidos: la presión equilibra lo que entra y lo que sale", "[fluids]") {
    std::mt19937 random(1);
    std::uniform_real_distribution<float> unit(-1, 1);
    Domain d;
    d.nx = 37, d.ny = 50, d.nz = 24;
    for (const bool open : {true, false}) {
        Grid<uint8_t> cells(d.nx + 2, d.ny + 2, d.nz + 2, kFluid);
        Velocity v(d);
        for (int k = 0; k < cells.nz; ++k)
            for (int j = 0; j < cells.ny; ++j)
                for (int i = 0; i < cells.nx; ++i) {
                    const bool border = i == 0 || j == 0 || k == 0 || i == cells.nx - 1 || j == cells.ny - 1 || k == cells.nz - 1;
                    if (border) cells(i, j, k) = open && j > 0 ? kAir : kSolid;
                    else if (Vec3(float(i) - 18, float(j) - 20, float(k) - 12).norm() < 7) cells(i, j, k) = kSolid;
                    else if (!open && j > 35) cells(i, j, k) = kAir;
                }
        for (int a = 0; a < 3; ++a) {
            Field& f = v.axis[size_t(a)];
            for (int k = 0; k < f.nz; ++k)
                for (int j = 0; j < f.ny; ++j)
                    for (int i = 0; i < f.nx; ++i)
                        if (cells(i + 1, j + 1, k + 1) != kSolid && cells(i + 1 - (a == 0), j + 1 - (a == 1), k + 1 - (a == 2)) != kSolid)
                            f(i, j, k) = unit(random);
        }
        CHECK(worstDivergence(v, cells) > 1);
        project(v, cells);
        CHECK(worstDivergence(v, cells) < 0.03f);
    }
}

TEST_CASE("fluidos: convertir en celdas respeta el volumen y las piezas pegadas", "[fluids]") {
    Bench b;
    const Domain d = Domain::make(Vec3(0, 0, 0), Vec3(4, 4, 4), 50);
    const NodeId box = b.add("box", {{"size", Vec3(2, 1.6f, 2.4f)}});
    const auto volume = [&](const Geometry& g) {
        const auto cells = voxelize(g, d);
        return double(std::count(cells.data.begin(), cells.data.end(), 1)) * std::pow(d.h, 3);
    };
    CHECK(volume(b.geometry(box)) == Approx(7.68).epsilon(0.02));
    CHECK(volume(b.geometry(b.add("voronoi_fracture", {{"pieces", 40}}, {box}))) == Approx(7.68).epsilon(0.02));
    CHECK(volume(b.geometry(b.add("sphere", {{"radius", 1.5}, {"segments", 64}, {"rings", 32}}))) == Approx(14.1).epsilon(0.03));
    CHECK(volume(b.geometry(b.add("grid"))) > 0);
}

TEST_CASE("fluidos: la superficie es cerrada y mira hacia fuera", "[fluids]") {
    Field f(24, 24, 24);
    for (int k = 0; k < 24; ++k)
        for (int j = 0; j < 24; ++j)
            for (int i = 0; i < 24; ++i) f(i, j, k) = (Vec3(float(i), float(j), float(k)) - Vec3::Constant(11.3f)).norm() - 7;
    const Geometry g = surfaceOf(f, Vec3::Zero(), 1);
    CHECK(isClosed(g));
    CHECK(signedVolume(g) == Approx(4.0 / 3 * kPi * 343).epsilon(0.03));
    f.fill(-1);  // lleno hasta el borde: también se cierra
    CHECK(isClosed(surfaceOf(f, Vec3::Zero(), 1)));
    CHECK(signedVolume(surfaceOf(f, Vec3::Zero(), 1)) > 20 * 20 * 20);
}

TEST_CASE("humo: sale, sube y un techo lo frena", "[fluids]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"radius", 0.5}, {"center", Vec3(0, 0.8f, 0)}});
    const NodeId free = b.add("smoke", {{"resolution", 36}, {"duration", 6}, {"fade", 0.0}}, {ball});
    const auto [startMass, startHeight] = smokeOf(*at(b, free, 6));
    CHECK(startMass > 0.1);
    const auto [mass, height] = smokeOf(*at(b, free, 30));
    CHECK(height > startHeight + 0.5);
    CHECK(mass == Approx(startMass).epsilon(0.35));
    const NodeId roof = b.add("box", {{"size", Vec3(4.2f, 0.4f, 4.2f)}, {"center", Vec3(0, 2, 0)}});
    const NodeId held = b.add("smoke", {{"resolution", 36}, {"duration", 6}, {"fade", 0.0}}, {ball, roof});
    const auto under = at(b, held, 24);
    REQUIRE(under->volumes.size() == 1);
    CHECK(under->bounds().max.y() < 2.1f);
}

TEST_CASE("humo: el fuego se enfría y deja humo", "[fluids]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"radius", 0.5}, {"center", Vec3(0, 0.8f, 0)}});
    const NodeId fire = b.add("smoke", {{"resolution", 32}, {"fire", 1.0}, {"smoke", 0.0}, {"duration", 5}}, {ball});
    const auto hottest = [&](int frame) {
        int hot = 0;
        for (const auto& v : at(b, fire, frame)->volumes)
            hot = std::max(hot, int(*std::max_element(v->heat.begin(), v->heat.end())));
        return hot;
    };
    CHECK(hottest(4) > 200);
    CHECK(hottest(40) < hottest(4) / 2);
    CHECK(smokeOf(*at(b, fire, 20)).first > 0.01);
}

TEST_CASE("humo: también sale de unas partículas y avisa si queda fuera", "[fluids]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"center", Vec3(0, 1.5f, 0)}});
    const NodeId dust = b.add("particles", {{"size", 0.2}}, {ball});
    CHECK(smokeOf(*at(b, b.add("smoke", {{"resolution", 24}}, {dust}), 5)).first > 0);
    const NodeId away = b.add("smoke", {{"resolution", 24}, {"center", Vec3(50, 0, 0)}}, {ball});
    CHECK_FALSE(b.warning(away).empty());
}

TEST_CASE("líquido: conserva el volumen y se queda plano en el fondo", "[fluids]") {
    Bench b;
    const NodeId block = b.add("box", {{"size", Vec3(1, 1.6f, 2)}, {"center", Vec3(-0.5f, 0.8f, 0)}});
    const NodeId water = b.add("liquid", {{"resolution", 24}, {"size", Vec3(2, 2, 2)}, {"center", Vec3(0, 1, 0)}, {"splash", 0.8}}, {block});
    const double start = signedVolume(*at(b, water, 1));
    CHECK(start == Approx(3.2).epsilon(0.12));
    CHECK(isClosed(*at(b, water, 10)));
    CHECK(at(b, water, 10)->bounds().max.x() > 0.3f);  // se derrama hacia el lado vacío
    const auto rest = at(b, water, 220);  // para entonces ya no hay olas
    CHECK(signedVolume(*rest) == Approx(start).epsilon(0.12));
    CHECK(rest->bounds().max.y() == Approx(0.8).margin(0.2));
    CHECK(rest->bounds().min.y() > -0.1f);
}

TEST_CASE("líquido: no entra en los obstáculos y el grifo no se agota", "[fluids]") {
    Bench b;
    const NodeId tap = b.add("sphere", {{"radius", 0.3}, {"center", Vec3(0, 2.4f, 0)}});
    const NodeId rock = b.add("sphere", {{"radius", 0.6}, {"center", Vec3(0, 0.8f, 0)}, {"segments", 32}, {"rings", 16}});
    const NodeId water = b.add("liquid", {{"resolution", 32}, {"mode", std::string("tap")}, {"output", std::string("points")}}, {tap, rock});
    CHECK(at(b, water, 30)->pointCount() > at(b, water, 10)->pointCount() * 3 / 2);
    float closest = 9;
    for (const Vec3& p : at(b, water, 30)->positions()) closest = std::min(closest, (p - Vec3(0, 0.8f, 0)).norm());
    CHECK(closest > 0.45f);
    CHECK(closest < 0.8f);  // pero sí lo moja
}

TEST_CASE("fluidos: el resultado se repite con un solo hilo", "[fluids]") {
    const auto run = [] {
        Bench b;
        const NodeId ball = b.add("sphere", {{"radius", 0.6}, {"center", Vec3(0, 1.5f, 0)}});
        const auto smoke = at(b, b.add("smoke", {{"resolution", 24}, {"fire", 0.5}}, {ball}), 8);
        return std::pair{smoke->volumes.at(0)->density, at(b, b.add("liquid", {{"resolution", 24}}, {ball}), 12)->positions()};
    };
    const auto many = run();
    const tbb::global_control one(tbb::global_control::max_allowed_parallelism, 1);
    CHECK(run() == many);
}

TEST_CASE("volúmenes: unir, mover y contar su tamaño", "[fluids]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"center", Vec3(0, 1.5f, 0)}});
    const NodeId smoke = b.add("smoke", {{"resolution", 24}}, {ball});
    CHECK(b.geometry(b.add("merge", {}, {smoke, ball, smoke})).volumes.size() == 2);
    const Geometry moved = b.geometry(b.add("transform", {{"translate", Vec3(10, 0, 0)}, {"uniform_scale", 2.0}}, {smoke}));
    CHECK(moved.volumes.at(0)->extent().isApprox(b.geometry(smoke).volumes.at(0)->extent() * 2));
    CHECK(moved.bounds().center().x() == Approx(10 + 2 * b.geometry(smoke).bounds().center().x()).margin(0.01));
    CHECK(moved.byteSize() > 1000);
}
