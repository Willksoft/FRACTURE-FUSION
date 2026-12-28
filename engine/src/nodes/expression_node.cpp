#include "expression.h"
#include "nodes/nodes.h"

namespace ff::nodes {

void registerExpression(Registry& registry) {
    registry.add({.id = "expression", .label = "Expresión", .category = category::modify,
                  .description = "Cambia la geometría con un código corto que se repite en cada punto o cara. Mucho más "
                                 "rápido que Python.",
                  .inputs = {{"Geometría"}, {"Otra", true}},
                  .params = {ParamSpec::choice("over", "Repetir en", {{"points", "Cada punto"}, {"prims", "Cada cara"}}),
                             ParamSpec::text("code", "Código",
                                             "// @P es la posición, @N la normal y @ptnum el número de punto.\n"
                                             "d = length({@P.x, 0, @P.z});\n"
                                             "@P.y += a * sin(6 * d - 4 * @Time);\n")
                                 .tip("Atributos: @nombre. Tiempo: @Time y @Frame. Funciones: sin, noise, rand, fit, lerp, "
                                      "clamp, length, normalize, rotate, point, nearest, closest, remove…"),
                             ParamSpec::real("a", "Valor a", 0.2, 0, 1), ParamSpec::real("b", "Valor b", 0, 0, 1),
                             ParamSpec::real("c", "Valor c", 0, 0, 1)},
                  .cook = [](CookContext& c) {
                      return expression::run(c, c.getString("code"),
                                             c.getString("over") == "points" ? expression::Over::Points : expression::Over::Prims,
                                             {{"a", c.getFloat("a")}, {"b", c.getFloat("b")}, {"c", c.getFloat("c")}});
                  },
                  .usesTime = [](const ParamMap& p) { return expression::usesTime(std::get<std::string>(p.at("code"))); }});
}

}  // namespace ff::nodes
