#include "cook_helpers.h"

#include "ff/clip.h"
#include "ff/voronoi.h"

#include <tbb/global_control.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <thread>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

/// Separa cada pieza en su propia geometría.
std::vector<Geometry> splitPieces(const Geometry& g) {
    const auto& pieces = *g.prims.find<int32_t>(attr::piece);
    const int32_t count = pieces.empty() ? 0 : 1 + *std::max_element(pieces.begin(), pieces.end());
    std::vector<std::vector<int32_t>> starts(size_t(count), {0}), verts{size_t(count)};
    for (size_t i = 0; i < g.primCount(); ++i) {
        const auto k = size_t(pieces[i]);
        for (int32_t v : g.prim(i)) verts[k].push_back(v);
        starts[k].push_back(int32_t(verts[k].size()));
    }
    std::vector<Geometry> result;
    for (size_t k = 0; k < size_t(count); ++k) result.push_back(Geometry::fromPolygons(g.positions(), starts[k], verts[k]));
    return result;
}

/// Las tres garantías de la fractura: piezas cerradas, con volumen, y que juntas
/// ocupan lo mismo que el original.
void requireSoundPieces(const Geometry& original, const Geometry& broken, double tolerance = 1e-4) {
    const double expected = signedVolume(original);
    double total = 0;
    size_t index = 0;
    for (const Geometry& piece : splitPieces(broken)) {
        INFO("pieza " << index++);
        REQUIRE(isClosed(piece));
        const double volume = signedVolume(piece);
        REQUIRE(volume > -1e-9 * expected);
        total += volume;
    }
    REQUIRE_THAT(total, WithinRel(expected, tolerance));
    // Ninguna pieza comparte puntos con otra y ambos atributos coinciden.
    const auto& ofPoint = *broken.points.find<int32_t>(attr::piece);
    const auto& ofPrim = *broken.prims.find<int32_t>(attr::piece);
    for (size_t i = 0; i < broken.primCount(); ++i)
        for (int32_t v : broken.prim(i)) REQUIRE(ofPoint[size_t(v)] == ofPrim[i]);
}

int pieceCount(const Geometry& g) {
    const auto* p = g.prims.find<int32_t>(attr::piece);
    return p && !p->empty() ? 1 + *std::max_element(p->begin(), p->end()) : 0;
}

Geometry shape(const std::string& name) {
    Bench b;
    if (name == "caja") return b.geometry(b.add("box"));
    if (name == "esfera") return b.geometry(b.add("sphere"));
    if (name == "roca")
        return b.geometry(b.add("noise", {{"amplitude", 0.4}}, {b.add("sphere", {{"segments", 64}, {"rings", 32}})}));
    if (name == "toro") return torus();
    if (name == "dos cajas") {
        Geometry g = unitCube();
        g.append(unitCube(Vec3(1.5f, 0.2f, 0)));
        return g;
    }
    throw std::logic_error(name);
}

}  // namespace

TEST_CASE("fracture: las piezas son sólidas y conservan el volumen", "[fracture]") {
    const std::string name = GENERATE("caja", "esfera", "roca", "toro", "dos cajas");
    const int pieces = GENERATE(1, 2, 10, 100);
    INFO(name << " en " << pieces);
    const Geometry original = shape(name);
    Bench b;
    Registry registry;
    for (const auto& t : Registry::builtin().types()) registry.add(NodeType(*t));
    registry.add({.id = "shape", .label = "Forma", .category = "Prueba", .description = {}, .inputs = {}, .params = {},
                  .cook = [&](CookContext&) { return original; }, .externalKey = {}});
    Graph graph(registry);
    const NodeId source = graph.addNode("shape"), fracture = graph.addNode("voronoi_fracture");
    graph.connect(source, fracture, 0);
    graph.setParam(fracture, "pieces", pieces);
    const auto result = Cooker().cook(graph, fracture);
    REQUIRE(result.geometry);
    CHECK(result.reports.at(fracture).state == NodeReport::State::Ok);
    CHECK(pieceCount(*result.geometry) >= pieces);
    requireSoundPieces(original, *result.geometry);
}

TEST_CASE("fracture: muchas semillas distintas dan siempre piezas sólidas", "[fracture]") {
    Bench b;
    const int seed = GENERATE(range(1, 25));
    INFO("semilla " << seed);
    const NodeId rock = b.add("noise", {{"amplitude", 0.6}, {"frequency", 2.5}, {"seed", seed}},
                              {b.add("sphere", {{"segments", 40}, {"rings", 20}})});
    const auto broken = b.geometry(b.add("voronoi_fracture", {{"pieces", 40}, {"seed", seed}}, {rock}));
    requireSoundPieces(b.geometry(rock), broken);
}

TEST_CASE("fracture: los cortes que pasan justo por vértices y caras también cierran", "[fracture]") {
    // Caja con divisiones cuyos planos de corte caen exactamente sobre ellas.
    Bench b;
    const Geometry box = b.geometry(b.add("box", {{"size", Vec3(4, 4, 4)}, {"divisions", 4}}));
    std::vector<Vec3> sites;
    for (int x = 0; x < 4; ++x)
        for (int y = 0; y < 4; ++y)
            for (int z = 0; z < 4; ++z) sites.emplace_back(float(x) - 1.5f, float(y) - 1.5f, float(z) - 1.5f);
    const Geometry broken = voronoiFracture(box, sites);
    requireSoundPieces(box, broken, 1e-9);
    CHECK(pieceCount(broken) == 64);
    for (const Geometry& piece : splitPieces(broken)) CHECK_THAT(signedVolume(piece), WithinAbs(1.0, 1e-6));
}

TEST_CASE("fracture: un corte que coincide con una cara no crea piezas vacías", "[fracture]") {
    const std::vector<Vec3> sites{Vec3(0, 0, 0), Vec3(1, 0, 0)};  // el plano x = 0.5 es una cara del cubo
    const Geometry broken = voronoiFracture(unitCube(), sites);
    CHECK(pieceCount(broken) == 1);
    requireSoundPieces(unitCube(), broken);
}

TEST_CASE("fracture: los puntos de corte repetidos cuentan una sola vez", "[fracture]") {
    const std::vector<Vec3> sites{Vec3(-0.2f, 0, 0), Vec3(0.2f, 0, 0), Vec3(-0.2f, 0, 0), Vec3(0.2f, 1e-9f, 0)};
    const Geometry broken = voronoiFracture(unitCube(), sites);
    CHECK(pieceCount(broken) == 2);
    requireSoundPieces(unitCube(), broken);
}

TEST_CASE("fracture: marca las caras interiores y solo esas", "[fracture]") {
    const std::vector<Vec3> sites{Vec3(-0.25f, 0, 0), Vec3(0.25f, 0, 0)};
    const Geometry broken = voronoiFracture(unitCube(), sites);
    const auto& inside = *broken.prims.find<int32_t>(attr::inside);
    int count = 0;
    for (size_t i = 0; i < broken.primCount(); ++i) {
        bool onCut = true;
        for (int32_t v : broken.prim(i)) onCut = onCut && std::abs(broken.positions()[size_t(v)].x()) < 1e-6f;
        CHECK(bool(inside[i]) == onCut);
        count += inside[i];
    }
    CHECK(count == 2);  // cada tapa es un solo polígono
}

TEST_CASE("fracture: las caras no se trocean más de lo necesario", "[fracture]") {
    Bench b;
    const NodeId ball = b.add("sphere");  // 2208 triángulos
    const Geometry broken = b.geometry(b.add("voronoi_fracture", {{"pieces", 30}}, {ball}));
    int interior = 0;
    for (int32_t v : *broken.prims.find<int32_t>(attr::inside)) interior += v;
    // Una celda de Voronoi tiene unas 15 caras; en un objeto convexo ninguna lleva huecos.
    CHECK(interior < 30 * 16);
    CHECK(broken.primCount() < 4500);
}

TEST_CASE("fracture: una tapa con hueco se triangula alrededor de él", "[fracture]") {
    // El plano x = 0 atraviesa un toro por dos sitios; el y = 0 deja una corona circular.
    const Geometry ring = torus();
    const Geometry broken = voronoiFracture(ring, std::vector<Vec3>{Vec3(0, -0.1f, 0), Vec3(0, 0.1f, 0)});
    CHECK(pieceCount(broken) == 2);
    requireSoundPieces(ring, broken);
    const TriMesh mesh = triangulate(broken);
    const auto& inside = *broken.prims.find<int32_t>(attr::inside);
    double area = 0;
    for (size_t i = 0; i < mesh.tris.size(); ++i) {
        if (!inside[size_t(mesh.sourcePrim[i])]) continue;
        const Vec3d a = mesh.points[size_t(mesh.tris[i][0])], b = mesh.points[size_t(mesh.tris[i][1])],
                    c = mesh.points[size_t(mesh.tris[i][2])];
        area += (b - a).cross(c - a).norm() / 2;
    }
    const double circle = 32 * std::sin(2 * kPi / 32) / 2;  // polígono de 32 lados y radio 1
    CHECK_THAT(area, WithinRel(2 * circle * (1.4 * 1.4 - 0.6 * 0.6), 1e-4));
}

TEST_CASE("fracture: el resultado no depende del número de hilos", "[fracture]") {
    const auto run = [](int threads) {
        tbb::global_control limit(tbb::global_control::max_allowed_parallelism, size_t(threads));
        Bench b;
        const NodeId rock = b.add("noise", {}, {b.add("sphere")});
        return b.geometry(b.add("voronoi_fracture", {{"pieces", 60}}, {rock}));
    };
    const Geometry one = run(1), four = run(4);
    CHECK(one.positions() == four.positions());
    CHECK(one.vertices() == four.vertices());
    CHECK(*one.prims.find<int32_t>("piece") == *four.prims.find<int32_t>("piece"));
}

TEST_CASE("fracture: conserva los atributos y los interpola en los cortes", "[fracture]") {
    Geometry cube = unitCube();
    auto& heat = cube.points.edit<float>("heat");
    for (size_t i = 0; i < cube.pointCount(); ++i) heat[i] = cube.positions()[i].x();
    auto& id = cube.prims.edit<int32_t>("face_id");
    for (size_t i = 0; i < id.size(); ++i) id[i] = int32_t(i) + 1;

    const std::vector<Vec3> sites{Vec3(-0.3f, 0.1f, 0), Vec3(0.2f, -0.1f, 0.2f), Vec3(0.1f, 0.3f, -0.3f)};
    const Geometry broken = voronoiFracture(cube, sites);
    const auto& newHeat = *broken.points.find<float>("heat");
    for (size_t i = 0; i < broken.pointCount(); ++i)
        CHECK_THAT(newHeat[i], WithinAbs(broken.positions()[i].x(), 1e-5));
    const auto& newId = *broken.prims.find<int32_t>("face_id");
    const auto& inside = *broken.prims.find<int32_t>(attr::inside);
    for (size_t i = 0; i < broken.primCount(); ++i) CHECK((newId[i] == 0) == (inside[i] == 1));
}

TEST_CASE("fracture: las partes que no se tocan pueden ser piezas distintas", "[fracture]") {
    const Geometry two = shape("dos cajas");
    const std::vector<Vec3> sites{Vec3(0.75f, 5, 0), Vec3(0.75f, -5, 0)};  // un corte horizontal cruza ambas
    CHECK(pieceCount(voronoiFracture(two, sites, {.splitIslands = true})) == 4);
    CHECK(pieceCount(voronoiFracture(two, sites, {.splitIslands = false})) == 2);
}

TEST_CASE("fracture: un hueco interior sigue perteneciendo a su pieza", "[fracture]") {
    Geometry hollow = unitCube();
    Geometry hole = unitCube(Vec3::Zero(), 0.5f);
    auto vertices = hole.vertices();
    for (size_t i = 0; i < 6; ++i) std::reverse(vertices.begin() + long(4 * i), vertices.begin() + long(4 * i + 4));
    hole.setTopology(hole.primStarts(), vertices);
    hollow.append(hole);
    CHECK_THAT(signedVolume(hollow), WithinAbs(0.875, 1e-6));

    const Geometry whole = voronoiFracture(hollow, std::vector<Vec3>{Vec3(0, 0, 0)});
    CHECK(pieceCount(whole) == 1);
    requireSoundPieces(hollow, whole);
    const Geometry halves = voronoiFracture(hollow, std::vector<Vec3>{Vec3(-0.2f, 0, 0), Vec3(0.2f, 0, 0)});
    CHECK(pieceCount(halves) == 2);
    requireSoundPieces(hollow, halves);
}

TEST_CASE("fracture: una malla abierta se corta sin tapas y se avisa", "[fracture]") {
    Bench b;
    const NodeId grid = b.add("grid");
    const NodeId points = b.add("scatter", {{"mode", std::string("surface")}, {"count", 8}}, {grid});
    const NodeId with = b.add("voronoi_fracture", {}, {grid, points}), without = b.add("voronoi_fracture", {}, {grid});
    for (NodeId id : {with, without}) {
        CHECK_THAT(b.warning(id), ContainsSubstring("abierta"));
        const Geometry broken = b.geometry(id);
        CHECK(pieceCount(broken) >= 8);
        for (int32_t v : *broken.prims.find<int32_t>(attr::inside)) CHECK(v == 0);
        double area = 0;
        const TriMesh mesh = triangulate(broken);
        for (const auto& t : mesh.tris)
            area += 0.5 * (mesh.points[size_t(t[1])] - mesh.points[size_t(t[0])])
                              .cross(mesh.points[size_t(t[2])] - mesh.points[size_t(t[0])]).norm();
        CHECK_THAT(area, WithinRel(16.0, 1e-4));
    }
}

TEST_CASE("fracture: los puntos conectados deciden las piezas", "[fracture]") {
    Bench b;
    const NodeId box = b.add("box"), points = b.add("scatter", {{"count", 7}}, {box});
    CHECK(pieceCount(b.geometry(b.add("voronoi_fracture", {{"pieces", 90}}, {box, points}))) == 7);
}

TEST_CASE("fracture: lo que no se puede romper se explica", "[fracture]") {
    Bench b;
    const NodeId points = b.add("scatter", {}, {b.add("box")});
    CHECK_THAT(b.error(b.add("voronoi_fracture", {}, {points})), ContainsSubstring("caras"));
    const NodeId nothing = b.add("merge");
    CHECK_FALSE(b.error(b.add("voronoi_fracture", {}, {nothing})).empty());
    CHECK_FALSE(b.error(b.add("voronoi_fracture", {}, {b.add("box"), nothing})).empty());
}

TEST_CASE("fracture: una rotura enorme se puede cancelar enseguida", "[fracture]") {
    Bench b;
    const NodeId ball = b.add("sphere", {{"segments", 200}, {"rings", 100}});
    const NodeId fracture = b.add("voronoi_fracture", {{"pieces", 10000}}, {ball});
    b.cook(ball);
    std::stop_source stop;
    std::chrono::steady_clock::time_point asked;
    std::jthread timer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        asked = std::chrono::steady_clock::now();
        stop.request_stop();
    });
    const auto result = b.cooker.cook(b.graph, fracture, {}, stop.get_token());
    CHECK(result.cancelled);
    CHECK(std::chrono::steady_clock::now() - asked < std::chrono::milliseconds(500));
}
