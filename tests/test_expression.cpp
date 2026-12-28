#include "cook_helpers.h"

#include <chrono>
#include <thread>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

namespace {

/// Resultado de `code`, que deja su valor en el atributo r del primer punto.
struct Lab : Bench {
    NodeId code(const std::string& text, ParamMap params = {}, std::vector<NodeId> in = {}) {
        params["code"] = text;
        if (in.empty()) in = {add("box")};
        return add("expression", {params.begin(), params.end()}, in);
    }
    float value(const std::string& text) {
        const Geometry g = geometry(code("@r = " + text + ";"));
        return (*g.points.find<float>("r"))[0];
    }
};

}  // namespace

TEST_CASE("expresión: prioridad, funciones y vectores", "[expression]") {
    Lab b;
    CHECK(b.value("1 + 2 * 3") == 7);
    CHECK(b.value("(1 + 2) * 3 - -1") == 10);
    CHECK(b.value("7 % 4 + 2 ** 3 ** 2") == 515);
    CHECK(b.value("-2 ** 2") == -4);
    CHECK(b.value("1 < 2 && !(3 == 4) || 0") == 1);
    CHECK(b.value("2 > 1 ? 5 : 6") == 5);
    CHECK_THAT(b.value("sin(pi / 2) + sqrt(16) + max(1, 2, 3)"), WithinAbs(8, 1e-6));
    CHECK(b.value("fit(5, 0, 10, 100, 200)") == 150);
    CHECK(b.value("clamp(9, 0, 1) + lerp(0, 10, 0.5)") == 6);
    CHECK(b.value("dot({1, 2, 3}, {1, 1, 1})") == 6);
    CHECK(b.value("cross({1, 0, 0}, {0, 1, 0}).z") == 1);
    CHECK(b.value("length(vec(3, 4, 0) * 2)") == 10);
    CHECK(b.value("1 / 0") == 0);
}

TEST_CASE("expresión: cambia los puntos y crea atributos con su tipo", "[expression]") {
    Lab b;
    const Geometry g = b.geometry(b.code("// sube todo\n@P.y += 2;\n@color = {1, 0.5, 0};\ni@id = @ptnum * 2;\n@peso = @P.y;"));
    CHECK(g.bounds().center().isApprox(Vec3(0, 2, 0)));
    CHECK((*g.points.find<Vec3>(attr::color))[3].isApprox(Vec3(1, 0.5f, 0)));
    CHECK((*g.points.find<int32_t>("id"))[3] == 6);
    CHECK((*g.points.find<float>("peso"))[0] == g.positions()[0].y());
}

TEST_CASE("expresión: variables, condiciones y bucles", "[expression]") {
    Lab b;
    const Geometry g = b.geometry(b.code("s = 0;\nfor (i = 0; i < 5; i += 1) { if (i == 3) continue; s += i; }\n"
                                         "while (1) { s += 1; if (s > 20) break; }\n@r = s;\n"
                                         "if (@P.x > 0) @lado = 1; else { @lado = -1; }"));
    CHECK((*g.points.find<float>("r"))[0] == 21);
    for (size_t i = 0; i < g.pointCount(); ++i)
        CHECK((*g.points.find<float>("lado"))[i] == (g.positions()[i].x() > 0 ? 1 : -1));
}

TEST_CASE("expresión: por caras, con centro, normal y borrado", "[expression]") {
    Lab b;
    const Geometry g = b.geometry(b.code("if (@N.y > 0.9) remove();\n@alto = @P.y;", {{"over", "prims"}}));
    CHECK(g.primCount() == 5);
    CHECK(g.pointCount() == 8);
    CHECK((*g.prims.find<float>("alto")).size() == 5);
    const Geometry p = b.geometry(b.code("if (@P.x > 0) remove();"));
    CHECK(p.pointCount() == 4);
    CHECK(p.primCount() == 1);
}

TEST_CASE("expresión: usa el tiempo, los valores del nodo y la segunda entrada", "[expression]") {
    Lab b;
    CHECK(b.value("@Frame + @Time") == 1);
    const Geometry g = b.geometry(b.code("@r = a + b * 10;", {{"a", 2.0}, {"b", 3.0}}));
    CHECK((*g.points.find<float>("r"))[0] == 32);
    const NodeId far = b.add("box", {{"center", Vec3(10, 0, 0)}});
    const Geometry two = b.geometry(b.code("@r = point(1, \"P\", @ptnum).x; @d = distance(@P, closest(1, @P)); @cerca = nearest(1, @P);", {}, {b.add("box"), far}));
    CHECK((*two.points.find<float>("r"))[0] == 9.5f);
    for (size_t i = 0; i < 8; ++i) {
        CHECK((*two.points.find<float>("d"))[i] == (two.positions()[i].x() > 0 ? 9 : 10));
        CHECK((*two.points.find<float>("cerca"))[i] >= 0);
    }
}

TEST_CASE("expresión: el azar y el ruido se repiten y quedan en su rango", "[expression]") {
    Lab b;
    const NodeId grid = b.add("grid", {{"columns", 60}, {"rows", 60}});
    const auto run = [&] { return b.geometry(b.code("@r = rand(@ptnum); @n = noise(@P * 3);", {}, {grid})); };
    const Geometry one = run(), two = run();
    CHECK(*one.points.find<float>("r") == *two.points.find<float>("r"));
    CHECK(*one.points.find<float>("n") == *two.points.find<float>("n"));
    double sum = 0;
    for (float r : *one.points.find<float>("r")) {
        CHECK((r >= 0 && r < 1));
        sum += r;
    }
    CHECK_THAT(sum / double(one.pointCount()), WithinAbs(0.5, 0.03));
}

TEST_CASE("expresión: los errores dicen la línea y el motivo", "[expression]") {
    Lab b;
    CHECK_THAT(b.error(b.code("@a = 1;\n@b = seno(1);")), ContainsSubstring("Línea 2") && ContainsSubstring("seno"));
    CHECK_THAT(b.error(b.code("@a = x;")), ContainsSubstring("«x»"));
    CHECK_THAT(b.error(b.code("@a = (1;")), ContainsSubstring("Línea 1"));
    CHECK_THAT(b.error(b.code("@a = {1,2,3} + sin({1,2,3}, 2);")), ContainsSubstring("sin"));
    CHECK_THAT(b.error(b.code("@P = 1; @x = @P.w;")), ContainsSubstring("w"));
    CHECK_THAT(b.error(b.code("@ptnum = 3;")), ContainsSubstring("ptnum"));
    CHECK_THAT(b.error(b.code("while (1) {}")), ContainsSubstring("no acaba"));
    CHECK_THAT(b.error(b.code(std::string(100000, '('))), ContainsSubstring("Línea 1"));
}

TEST_CASE("expresión: un número imposible no llega a las posiciones", "[expression]") {
    Lab b;
    const Geometry g = b.geometry(b.code("@P.x = log(-1); @P.y = exp(10000);"));
    for (const Vec3& p : g.positions()) CHECK(p.allFinite());
}

TEST_CASE("expresión: se puede cancelar aunque los bucles sean cortos y lentos", "[expression]") {
    Lab b;
    std::string body;
    for (int i = 0; i < 100; ++i) body += "x = x + vnoise(@P * 3, 12);";
    const NodeId id = b.code("x = @P; for (j = 0; j < 1000; j++) {" + body + "} @P = x;", {}, {b.add("grid", {{"rows", 60}, {"columns", 60}})});
    std::stop_source stop;
    std::chrono::steady_clock::time_point asked;
    std::jthread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        asked = std::chrono::steady_clock::now();
        stop.request_stop();
    });
    b.cooker.cook(b.graph, id, {}, stop.get_token());
    CHECK(stop.stop_requested());
    later.join();
    CHECK(std::chrono::steady_clock::now() - asked < std::chrono::seconds(1));
}

TEST_CASE("expresión: no se pueden crear atributos sin límite", "[expression]") {
    Lab b;
    const auto many = [&](int n) {
        std::string text;
        for (int i = 0; i < n; ++i) text += "v@a" + std::to_string(i) + " = 1;";
        return b.code(text);
    };
    CHECK(b.geometry(many(50)).points.find<Vec3>("a49"));
    CHECK_THAT(b.error(many(1000)), ContainsSubstring("atributos"));
}
