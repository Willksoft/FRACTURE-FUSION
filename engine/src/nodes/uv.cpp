#include "ff/texture.h"

#include "nodes/nodes.h"

namespace ff::nodes {

void registerUv(Registry& registry) {
    registry.add({.id = "uv", .label = "Proyectar textura", .category = category::look,
                  .description = "Decide cómo se coloca la imagen del material. Va antes de romper o animar el objeto: "
                                 "desde aquí la imagen acompaña a la superficie.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::choice("mode", "Forma", {{"box", "Caja"}, {"plane", "Plana"}, {"cylinder", "Cilindro"},
                                                                 {"sphere", "Esfera"}}),
                             ParamSpec::boolean("fit", "Una vez en todo el objeto", false)
                                 .tip("En la caja y la plana. Si no, la imagen se repite con el tamaño de abajo."),
                             ParamSpec::real("width", "Ancho de la imagen (m)", 1, 0.1, 10).limits(1e-4, 1e6),
                             ParamSpec::real("height", "Alto de la imagen (m)", 1, 0.1, 10).limits(1e-4, 1e6),
                             ParamSpec::real("turn", "Giro (grados)", 0, -180, 180),
                             ParamSpec::vector("move", "Desplazamiento", Vec3(0, 0, 0), -1, 1).tip("En partes de la imagen. El tercer valor no se usa."),
                             ParamSpec::choice("axis", "La plana mira hacia", {{"z", "Z, de frente"}, {"x", "X, de lado"}, {"y", "Y, desde arriba"}}),
                             ParamSpec::integer("repeat", "Repeticiones alrededor", 1, 1, 12).limits(1, 1000).tip("En el cilindro y la esfera."),
                             ParamSpec::integer("repeat_up", "Repeticiones a lo alto", 1, 1, 12).limits(1, 1000).tip("En el cilindro y la esfera.")},
                  .cook = [](CookContext& c) {
                      Geometry g = c.input(0);
                      if (g.primCount() == 0) c.warn("No hay ninguna cara en la que poner la imagen");
                      const std::string &mode = c.getString("mode"), &axis = c.getString("axis");
                      const Vec3 move = c.getVec3("move");
                      using Mode = ProjectionOptions::Mode;
                      projectTexture(g, {.mode = mode == "box" ? Mode::Box : mode == "plane" ? Mode::Plane : mode == "cylinder" ? Mode::Cylinder : Mode::Sphere,
                                         .axis = axis[0] - 'x', .fit = c.getBool("fit"), .width = float(c.getFloat("width")),
                                         .height = float(c.getFloat("height")), .turn = float(c.getFloat("turn")), .move = Vec2(move.x(), move.y()),
                                         .repeat = c.getInt("repeat"), .repeatUp = c.getInt("repeat_up")});
                      return g;
                  }});
}

}  // namespace ff::nodes
