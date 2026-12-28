#include "ff/look.h"

#include "nodes/nodes.h"

namespace ff::nodes {

void registerLook(Registry& registry) {
    registry.add({.id = "material", .label = "Material", .category = category::look,
                  .description = "Da color y acabado a un objeto. El metal, el vidrio y la luz se ven en el render final.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::choice("where", "Se aplica a", {{"all", "Todo"}, {"outside", "El exterior"},
                                                                        {"cuts", "Los cortes"}}),
                             ParamSpec::vector("color", "Color", Vec3(0.7f, 0.7f, 0.7f), 0, 1).limits(0, 1),
                             ParamSpec::real("roughness", "Rugosidad", 0.5, 0, 1).limits(0, 1)
                                 .tip("0: pulido como un espejo. 1: mate."),
                             ParamSpec::real("metal", "Metal", 0, 0, 1).limits(0, 1),
                             ParamSpec::real("glass", "Vidrio o agua", 0, 0, 1).limits(0, 1),
                             ParamSpec::real("emission", "Luz propia", 0, 0, 20).limits(0, 1e5)},
                  .cook = [](CookContext& c) {
                      Geometry g = c.input(0);
                      setMaterial(g, {c.getVec3("color"), float(c.getFloat("roughness")), float(c.getFloat("metal")),
                                      float(c.getFloat("emission")), float(c.getFloat("glass"))}, c.getString("where"));
                      return g;
                  }});
    const SceneSettings d;
    registry.add({.id = "scene", .label = "Escena", .category = category::look,
                  .description = "Sol, cielo, suelo y cámara para el render final. Va al final, después de unir los objetos.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::boolean("use_camera", "Usar esta cámara", false)
                                 .tip("Si no, el render se hace desde donde estés mirando."),
                             ParamSpec::vector("camera", "Posición de la cámara", d.camera, -20, 20),
                             ParamSpec::vector("target", "Mira hacia", d.target, -10, 10),
                             ParamSpec::real("fov", "Campo de visión (grados)", d.fov, 10, 90).limits(1, 170),
                             ParamSpec::real("aperture", "Desenfoque", d.aperture, 0, 0.3).limits(0, 100)
                                 .tip("Desenfoca lo que está más cerca o más lejos del punto al que mira."),
                             ParamSpec::real("sun", "Sol", d.sun, 0, 10).limits(0, 1e5),
                             ParamSpec::real("sun_height", "Altura del sol (grados)", d.sunHeight, 0, 90).limits(-90, 90),
                             ParamSpec::real("sun_turn", "Dirección del sol (grados)", d.sunTurn, -180, 180),
                             ParamSpec::real("sun_size", "Sombras suaves", d.sunSize, 0.2, 20).limits(0.1, 60),
                             ParamSpec::vector("sun_color", "Color del sol", d.sunColor, 0, 1).limits(0, 1),
                             ParamSpec::real("sky", "Luz del cielo", d.sky, 0, 3).limits(0, 1e4),
                             ParamSpec::vector("sky_color", "Color del cielo", d.skyColor, 0, 1).limits(0, 1),
                             ParamSpec::boolean("ground", "Suelo", d.ground),
                             ParamSpec::real("ground_height", "Altura del suelo", 0, -5, 5),
                             ParamSpec::vector("ground_color", "Color del suelo", d.groundColor, 0, 1).limits(0, 1),
                             ParamSpec::real("exposure", "Exposición", 0, -4, 4).limits(-20, 20)},
                  .cook = [](CookContext& c) {
                      Geometry g = c.input(0);
                      const auto real = [&](const char* name) { return float(c.getFloat(name)); };
                      SceneSettings s;
                      s.hasCamera = c.getBool("use_camera");
                      s.camera = c.getVec3("camera");
                      s.target = c.getVec3("target");
                      s.fov = real("fov");
                      s.aperture = real("aperture");
                      s.sun = real("sun");
                      s.sunHeight = real("sun_height");
                      s.sunTurn = real("sun_turn");
                      s.sunSize = real("sun_size");
                      s.sunColor = c.getVec3("sun_color");
                      s.sky = real("sky");
                      s.skyColor = c.getVec3("sky_color");
                      s.ground = c.getBool("ground");
                      s.autoGround = false;
                      s.groundHeight = real("ground_height");
                      s.groundColor = c.getVec3("ground_color");
                      s.exposure = real("exposure");
                      if (s.hasCamera && (s.camera - s.target).norm() < 1e-4f) c.warn("La cámara está en el mismo punto al que mira");
                      s.store(g);
                      return g;
                  }});
}

}  // namespace ff::nodes
