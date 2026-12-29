#include "ff/look.h"
#include "ff/texture.h"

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
                             ParamSpec::real("emission", "Luz propia", 0, 0, 20).limits(0, 1e5),
                             ParamSpec::imageFile("texture", "Imagen de color")
                                 .tip("PNG, JPG, TGA, BMP, HDR o EXR. Con el nodo «Proyectar textura» se elige cómo se coloca."),
                             ParamSpec::boolean("tint", "Teñir la imagen con el color", false),
                             ParamSpec::imageFile("rough_texture", "Imagen de rugosidad")
                                 .tip("Lo claro es mate y lo oscuro, brillante. Sustituye a la rugosidad."),
                             ParamSpec::imageFile("bump_texture", "Imagen de relieve")
                                 .tip("Lo claro sobresale. Se ve en el render final."),
                             ParamSpec::real("bump", "Altura del relieve (m)", 0.01, 0, 0.1).limits(-100, 100),
                             ParamSpec::imageFile("normal_texture", "Mapa de normales")
                                 .tip("La imagen azulada que traen muchos materiales. Da detalle a la luz sin añadir caras."),
                             ParamSpec::real("normal_amount", "Fuerza de las normales", 1, 0, 2).limits(-10, 10)
                                 .tip("Si los bultos parecen hoyos, la imagen es de estilo DirectX: activa la casilla de abajo."),
                             ParamSpec::boolean("normal_flip", "Verde hacia abajo (DirectX)", false),
                             ParamSpec::real("skin", "Piel", 0, 0, 1).limits(0, 1)
                                 .tip("La luz entra un poco y sale enrojecida, como en la piel, la cera o el mármol. Se ve en el render final."),
                             ParamSpec::real("hair", "Pelo", 0, 0, 1).limits(0, 1)
                                 .tip("Brillo alargado de las hebras. En la imagen, van de abajo arriba.")},
                  .cook = [](CookContext& c) {
                      Geometry g = c.input(0);
                      Material m{c.getVec3("color"), float(c.getFloat("roughness")), float(c.getFloat("metal")),
                                 float(c.getFloat("emission")), float(c.getFloat("glass"))};
                      m.skin = float(c.getFloat("skin"));
                      m.hair = float(c.getFloat("hair"));
                      const auto image = [&](const char* name) {
                          if (c.getString(name).empty()) return 0;
                          try {
                              return textures::add(c.getPath(name));
                          } catch (const std::runtime_error& e) {
                              throw CookError(e.what());
                          }
                      };
                      if ((m.texture = image("texture")) && !c.getBool("tint")) m.color = Vec3::Ones();
                      if ((m.roughTexture = image("rough_texture"))) m.roughness = 1;
                      if ((m.bumpTexture = image("bump_texture"))) m.bump = float(c.getFloat("bump"));
                      if (!c.getString("normal_texture").empty()) {
                          try {
                              m.normalTexture = c.getBool("normal_flip") ? textures::addFlipped(c.getPath("normal_texture")) : textures::add(c.getPath("normal_texture"));
                          } catch (const std::runtime_error& e) {
                              throw CookError(e.what());
                          }
                          m.normalAmount = float(c.getFloat("normal_amount"));
                      }
                      setMaterial(g, m, c.getString("where"));
                      return g;
                  },
                  .externalKey = [](const CookContext& c) { return filesKey(c, {"texture", "rough_texture", "bump_texture", "normal_texture"}); }});
    const SceneSettings d;
    registry.add({.id = "scene", .label = "Escena", .category = category::look,
                  .description = "Sol, cielo, suelo y cámara para el render final. Va al final, después de unir los objetos.",
                  .inputs = {{"Geometría"}, {"Cámara", true}},
                  .params = {ParamSpec::boolean("use_camera", "Usar esta cámara", false)
                                 .tip("Si no, el render se hace desde donde estés mirando. No hace falta si conectas una cámara, como la de «Seguir cámara»."),
                             ParamSpec::vector("camera", "Posición de la cámara", d.camera, -20, 20),
                             ParamSpec::vector("target", "Mira hacia", d.target, -10, 10),
                             ParamSpec::real("fov", "Campo de visión (grados)", d.fov, 10, 90).limits(1, 170),
                             ParamSpec::real("roll", "Inclinación (grados)", 0, -45, 45).limits(-360, 360),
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
                             ParamSpec::real("exposure", "Exposición", 0, -4, 4).limits(-20, 20),
                             ParamSpec::imageFile("environment", "Fotografía de 360°")
                                 .tip("Rodea e ilumina la escena, y se ve al fondo y en los reflejos. HDR o EXR, que guardan la luz de verdad, o JPG. Sustituye al sol y al cielo de color; «Luz del cielo» la hace más fuerte. El suelo se funde con ella y recoge las sombras."),
                             ParamSpec::real("environment_turn", "Giro de la fotografía (grados)", 0, -180, 180)},
                  .cook = [](CookContext& c) {
                      Geometry g = c.input(0);
                      const auto real = [&](const char* name) { return float(c.getFloat(name)); };
                      const SceneSettings before = SceneSettings::of(g);
                      SceneSettings s;
                      s.hasCamera = c.getBool("use_camera");
                      s.camera = c.getVec3("camera");
                      s.target = c.getVec3("target");
                      s.fov = real("fov");
                      s.roll = real("roll");
                      if (c.hasInput(1)) {
                          const SceneSettings other = SceneSettings::of(c.input(1));
                          if (!other.hasCamera) throw CookError("Lo que está conectado en «Cámara» no trae ninguna");
                          s.hasCamera = true;
                          s.camera = other.camera, s.target = other.target, s.fov = other.fov, s.roll = other.roll;
                      }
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
                      s.fade = before.fade;
                      if (!c.getString("environment").empty()) {
                          try {
                              s.environment = textures::add(c.getPath("environment"));
                          } catch (const std::runtime_error& e) {
                              throw CookError(e.what());
                          }
                          s.environmentTurn = real("environment_turn");
                      } else if (before.environment) {
                          // La puso antes «Luz de un lugar».
                          s.environment = before.environment;
                          s.environmentTurn = before.environmentTurn + real("environment_turn");
                          s.sky *= before.sky;
                      }
                      if (s.environment) s.sun = 0;  // el sol ya sale en la fotografía
                      if (s.hasCamera && (s.camera - s.target).norm() < 1e-4f) c.warn("La cámara está en el mismo punto al que mira");
                      s.store(g);
                      return g;
                  },
                  .externalKey = [](const CookContext& c) { return filesKey(c, {"environment"}); }});
}

}  // namespace ff::nodes
