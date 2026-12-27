#pragma once

#include "ff/graph.h"

#include <atomic>

namespace fftest {

/// Nodos mínimos que cuentan cuántas veces se ejecutan.
struct TestNodes {
    ff::Registry registry;
    std::map<std::string, int> runs;

    TestNodes() {
        using namespace ff;
        auto valueParam = [] { return ParamSpec::real("value", "Valor", 1.0, 0, 10).limits(-100, 100); };
        registry.add({.id = "source", .label = "Fuente", .category = "Prueba", .description = {}, .inputs = {},
                      .params = {valueParam(), ParamSpec::integer("count", "Cantidad", 1, 1, 10).limits(1, 1000000),
                                 ParamSpec::choice("mode", "Modo", {{"a", "A"}, {"b", "B"}})},
                      .cook = [this](CookContext& c) {
                          ++runs["source"];
                          return Geometry::fromPoints(std::vector<Vec3>(size_t(c.getInt("count")),
                                                                        Vec3(float(c.getFloat("value")), 0, 0)));
                      }, .externalKey = {}});
        registry.add({.id = "add", .label = "Sumar", .category = "Prueba", .description = {},
                      .inputs = {{"Entrada"}}, .params = {valueParam()},
                      .cook = [this](CookContext& c) {
                          ++runs["add"];
                          Geometry g = c.input(0);
                          for (Vec3& p : g.editPositions()) p.x() += float(c.getFloat("value"));
                          return g;
                      }, .externalKey = {}});
        registry.add({.id = "join", .label = "Juntar", .category = "Prueba", .description = {},
                      .inputs = {}, .variadic = true, .params = {},
                      .cook = [this](CookContext& c) {
                          ++runs["join"];
                          Geometry g;
                          for (size_t i = 0; i < c.inputCount(); ++i) g.append(c.input(i));
                          return g;
                      }, .externalKey = {}});
        registry.add({.id = "fail", .label = "Fallar", .category = "Prueba", .description = {},
                      .inputs = {{"Entrada", true}}, .params = {},
                      .cook = [](CookContext&) -> Geometry { throw CookError("esto no funciona"); },
                      .externalKey = {}});
        registry.add({.id = "warn", .label = "Avisar", .category = "Prueba", .description = {},
                      .inputs = {{"Entrada"}}, .params = {},
                      .cook = [this](CookContext& c) {
                          ++runs["warn"];
                          c.warn("cuidado");
                          return c.input(0);
                      }, .externalKey = {}});
        registry.add({.id = "slow", .label = "Lento", .category = "Prueba", .description = {}, .inputs = {},
                      .params = {},
                      .cook = [this](CookContext& c) -> Geometry {
                          ++runs["slow"];
                          for (;;) c.checkCancelled();
                      }, .externalKey = {}});
    }
};

}  // namespace fftest
