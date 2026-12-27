#include "test_registry.h"

#include "ff/cooker.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

using namespace ff;
using namespace fftest;
using State = NodeReport::State;

namespace {

struct Chain {
    TestNodes nodes;
    Graph graph{nodes.registry};
    NodeId source = graph.addNode("source"), first = graph.addNode("add"), second = graph.addNode("add");
    Chain() {
        graph.connect(source, first, 0);
        graph.connect(first, second, 0);
    }
};

float x(const CookResult& r) { return r.geometry->positions().at(0).x(); }

}  // namespace

TEST_CASE("cooker: calcula una cadena de nodos", "[cooker]") {
    Chain c;
    Cooker cooker;
    const auto result = cooker.cook(c.graph, c.second);
    REQUIRE(result.geometry);
    CHECK(x(result) == 3.f);
    CHECK(result.reports.at(c.second).points == 1);
}

TEST_CASE("cooker: un cambio solo recalcula lo que depende de él", "[cooker]") {
    Chain c;
    Cooker cooker;
    cooker.cook(c.graph, c.second);
    c.nodes.runs.clear();

    cooker.cook(c.graph, c.second);
    CHECK(c.nodes.runs.empty());

    c.graph.setParam(c.second, "value", 5.0);
    const auto result = cooker.cook(c.graph, c.second);
    CHECK(x(result) == 7.f);
    CHECK(c.nodes.runs["source"] == 0);
    CHECK(c.nodes.runs["add"] == 1);
    CHECK(result.reports.at(c.first).cached);
    CHECK_FALSE(result.reports.at(c.second).cached);
}

TEST_CASE("cooker: mover un nodo o cambiarle el nombre no recalcula", "[cooker]") {
    Chain c;
    Cooker cooker;
    cooker.cook(c.graph, c.second);
    c.nodes.runs.clear();
    c.graph.setPosition(c.first, 50, 50);
    c.graph.setName(c.first, "otro");
    cooker.cook(c.graph, c.second);
    CHECK(c.nodes.runs.empty());
}

TEST_CASE("cooker: volver a un valor anterior sale de la caché", "[cooker]") {
    Chain c;
    Cooker cooker;
    cooker.cook(c.graph, c.second);
    c.graph.setParam(c.source, "value", 8.0);
    cooker.cook(c.graph, c.second);
    c.nodes.runs.clear();
    c.graph.setParam(c.source, "value", 1.0);
    CHECK(x(cooker.cook(c.graph, c.second)) == 3.f);
    CHECK(c.nodes.runs.empty());
}

TEST_CASE("cooker: un nodo compartido se calcula una sola vez", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), j = g.addNode("join");
    g.connect(a, j, 0);
    g.connect(a, j, 1);
    Cooker cooker;
    CHECK(cooker.cook(g, j).geometry->pointCount() == 2);
    CHECK(nodes.runs["source"] == 1);
}

TEST_CASE("cooker: el error señala al nodo culpable", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId bad = g.addNode("fail"), after = g.addNode("add");
    g.connect(bad, after, 0);
    Cooker cooker;
    const auto result = cooker.cook(g, after);
    CHECK_FALSE(result.geometry);
    CHECK(result.reports.at(bad).state == State::Error);
    CHECK(result.reports.at(bad).message == "esto no funciona");
    CHECK(result.reports.at(after).state == State::Blocked);
}

TEST_CASE("cooker: una entrada obligatoria sin conectar se explica", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("add");
    Cooker cooker;
    const auto result = cooker.cook(g, a);
    CHECK_FALSE(result.geometry);
    CHECK(result.reports.at(a).state == State::Error);
    CHECK(result.reports.at(a).message.find("Entrada") != std::string::npos);
}

TEST_CASE("cooker: los avisos se conservan al salir de la caché", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), w = g.addNode("warn");
    g.connect(a, w, 0);
    Cooker cooker;
    for (int i = 0; i < 2; ++i) {
        const auto report = cooker.cook(g, w).reports.at(w);
        CHECK(report.state == State::Warning);
        CHECK(report.message == "cuidado");
    }
    CHECK(nodes.runs["warn"] == 1);
}

TEST_CASE("cooker: se puede cancelar a mitad de un cálculo", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId s = g.addNode("slow");
    Cooker cooker;
    std::stop_source stop;
    std::jthread timer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        stop.request_stop();
    });
    const auto result = cooker.cook(g, s, {}, stop.get_token());
    CHECK(result.cancelled);
    CHECK_FALSE(result.geometry);
}

TEST_CASE("cooker: la caché respeta su límite de memoria", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source");
    g.setParam(a, "count", 1000);  // 12 kB por resultado
    Cooker cooker(50'000);
    for (int i = 0; i < 20; ++i) {
        g.setParam(a, "value", double(i));
        REQUIRE(cooker.cook(g, a).geometry);
        REQUIRE(cooker.cacheByteSize() <= 50'000);
    }
    CHECK(cooker.cacheByteSize() > 20'000);
    nodes.runs.clear();
    cooker.cook(g, a);  // lo último usado sigue guardado
    CHECK(nodes.runs["source"] == 0);

    g.setParam(a, "count", 100'000);  // más grande que toda la caché: se calcula igual
    CHECK(cooker.cook(g, a).geometry->pointCount() == 100'000);
    CHECK(cooker.cacheByteSize() <= 50'000);
}

TEST_CASE("cooker: pedir un nodo que no existe da un resultado vacío", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    Cooker cooker;
    const auto result = cooker.cook(g, kNoNode);
    CHECK_FALSE(result.geometry);
    CHECK(result.reports.empty());
}

TEST_CASE("cooker: una cadena muy larga no agota la pila", "[cooker]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    NodeId last = g.addNode("source");
    for (int i = 0; i < 3000; ++i) {
        const NodeId next = g.addNode("add");
        REQUIRE(g.connect(last, next, 0));
        last = next;
    }
    Cooker cooker;
    CHECK(x(cooker.cook(g, last)) == 3001.f);
}
