#include "test_registry.h"

#include <catch2/catch_test_macros.hpp>

using namespace ff;
using namespace fftest;

TEST_CASE("graph: un nodo nuevo trae sus valores por defecto y un nombre único", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), b = g.addNode("source");
    CHECK(std::get<double>(g.find(a)->params.at("value")) == 1.0);
    CHECK(std::get<std::string>(g.find(a)->params.at("mode")) == "a");
    CHECK(g.find(a)->name != g.find(b)->name);
    CHECK(g.displayNode() == a);
    CHECK_THROWS_AS(g.addNode("no_existe"), std::invalid_argument);
}

TEST_CASE("graph: un círculo se rechaza y no cambia nada", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("add"), b = g.addNode("add"), c = g.addNode("add");
    REQUIRE(g.connect(a, b, 0));
    REQUIRE(g.connect(b, c, 0));
    const Graph before = g;
    CHECK_FALSE(g.connect(c, a, 0));
    CHECK_FALSE(g.connect(a, a, 0));
    CHECK_FALSE(g.connect(a, b, 5));
    CHECK_FALSE(g.connect(99, b, 0));
    CHECK(g == before);
}

TEST_CASE("graph: borrar un nodo intermedio libera las entradas que lo usaban", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), b = g.addNode("add"), c = g.addNode("add");
    g.connect(a, b, 0);
    g.connect(b, c, 0);
    g.setDisplayNode(b);
    g.removeNode(b);
    CHECK(g.find(b) == nullptr);
    CHECK(g.find(c)->inputs[0] == kNoNode);
    CHECK(g.displayNode() == a);  // se sigue viendo lo más parecido
    CHECK(g.upstream(c) == std::vector<NodeId>{c});
}

TEST_CASE("graph: un nodo de entradas múltiples crece y se compacta", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), b = g.addNode("source"), j = g.addNode("join");
    CHECK(g.connect(a, j, 0));
    CHECK(g.connect(b, j, 1));
    CHECK_FALSE(g.connect(b, j, 3));
    CHECK(g.find(j)->inputs == std::vector<NodeId>{a, b});
    g.disconnect(j, 0);
    CHECK(g.find(j)->inputs == std::vector<NodeId>{b});
    g.removeNode(b);
    CHECK(g.find(j)->inputs.empty());
}

TEST_CASE("graph: los valores se validan y se ajustan a sus límites", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source");
    g.setParam(a, "value", 1e9);
    CHECK(std::get<double>(g.find(a)->params.at("value")) == 100.0);
    g.setParam(a, "value", 3);  // un entero vale para un valor real
    CHECK(std::get<double>(g.find(a)->params.at("value")) == 3.0);
    g.setParam(a, "count", 0);
    CHECK(std::get<int>(g.find(a)->params.at("count")) == 1);
    CHECK_THROWS_AS(g.setParam(a, "value", std::string("x")), std::invalid_argument);
    CHECK_THROWS_AS(g.setParam(a, "value", std::nan("")), std::invalid_argument);
    CHECK_THROWS_AS(g.setParam(a, "mode", std::string("z")), std::invalid_argument);
    CHECK_THROWS_AS(g.setParam(a, "nada", 1.0), std::invalid_argument);
}

TEST_CASE("graph: duplicar conserva las conexiones internas", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), b = g.addNode("add"), c = g.addNode("add");
    g.connect(a, b, 0);
    g.connect(b, c, 0);
    const auto copies = g.duplicate({b, c}, 10, 20);
    REQUIRE(copies.size() == 2);
    CHECK(g.find(copies[0])->inputs[0] == a);          // la entrada externa se mantiene
    CHECK(g.find(copies[1])->inputs[0] == copies[0]);  // la interna apunta a la copia
    CHECK(g.find(copies[1])->name != g.find(c)->name);
}

TEST_CASE("graph: los nombres no se repiten", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    const NodeId a = g.addNode("source"), b = g.addNode("source");
    g.setName(a, "roca");
    g.setName(b, "roca");
    CHECK(g.find(a)->name == "roca");
    CHECK(g.find(b)->name == "roca1");
    g.setName(a, "  ");
    CHECK(g.find(a)->name == "roca");
    CHECK(g.findByName("roca1")->id == b);
}

TEST_CASE("graph: el orden de cálculo pone antes las dependencias", "[graph]") {
    TestNodes nodes;
    Graph g(nodes.registry);
    // Rombo: a alimenta a b y a c, y ambos a j.
    const NodeId j = g.addNode("join"), b = g.addNode("add"), c = g.addNode("add"), a = g.addNode("source");
    g.connect(a, b, 0);
    g.connect(a, c, 0);
    g.connect(b, j, 0);
    g.connect(c, j, 1);
    CHECK(g.upstream(j) == std::vector<NodeId>{a, b, c, j});
}
