#include "builder.h"
#include "nodes/nodes.h"
#include "words.h"

#include <cmath>

// Provisional: un maniquí. Lo sustituye el taller de personas.
namespace ff::nodes {

void registerHuman(Registry& r) {
    r.add({.id = "human", .label = "Persona", .category = category::cinema, .description = "Provisional.", .inputs = {{"Voz", true}},
           .params = {ParamSpec::choice("sex", "Sexo", {{"female", "Mujer"}, {"male", "Hombre"}}), ParamSpec::real("age", "Edad", 30, 5, 90), ParamSpec::real("weight", "Peso", 0.5, 0, 1), ParamSpec::real("height", "Altura", 1.7, 0.5, 2.3),
                      ParamSpec::vector("top_color", "Ropa", Vec3(0.5f, 0.2f, 0.2f), 0, 1), ParamSpec::vector("position", "Posición", Vec3(0, 0, 0), -5, 5), ParamSpec::real("turn", "Giro", 0, -360, 360), ParamSpec::text("acting", "Actuación", "")},
           .cook = [](CookContext& c) {
               Vec3 at = c.getVec3("position");
               double turn = c.getFloat("turn");
               bool seated = false;
               for (const std::string& line : words::lines(c.getString("acting"))) {
                   const auto w = words::split(words::plain(line));
                   if (w.size() < 2) continue;
                   const double when = words::number(w[0]).value_or(0);
                   if (when > c.seconds()) break;
                   if (w[1] == "sentado") seated = true;
                   if (w[1] == "de") seated = false;
                   if (w[1] == "gira") turn = words::number(w[2]).value_or(0);
                   if (w[1] == "anda" || w[1] == "corre") {
                       const Vec3 to(float(*words::number(w[2])), float(*words::number(w[3])), float(*words::number(w[4])));
                       const double k = std::min(1.0, (c.seconds() - when) / *words::number(w[6]));
                       turn = std::atan2(to.x() - at.x(), to.z() - at.z()) * 180 / kPi;
                       at += (to - at) * float(k);
                   }
               }
               const float h = float(c.getFloat("height"));
               Material skin, cloth;
               skin.color = Vec3(0.75f, 0.55f, 0.45f), cloth.color = c.getVec3("top_color");
               Builder b;
               const float drop = seated ? 0.45f - 0.5f * h : 0, back = seated ? -0.42f : 0;
               b.cushion({-0.2f, 0.5f * h + drop, back - 0.12f}, {0.2f, 0.83f * h + drop, back + 0.12f}, cloth, 0.5f);
               b.cushion({-0.08f, 0.87f * h + drop, back - 0.09f}, {0.08f, h + drop, back + 0.1f}, skin, 0.5f, 0.4f);
               b.box({-0.02f, 0.925f * h + drop, back + 0.1f}, {0.02f, 0.945f * h + drop, back + 0.15f}, skin, 0.5f, 0.01f);
               if (seated) b.cushion({-0.18f, 0.42f, back}, {0.18f, 0.56f, 0.05f}, cloth, 0.5f), b.cushion({-0.16f, 0, -0.06f}, {0.16f, 0.45f, 0.08f}, cloth, 0.5f);
               else b.cushion({-0.16f, 0, -0.09f}, {0.16f, 0.52f * h, 0.09f}, cloth, 0.5f);
               const float a = float(turn * kPi / 180);
               for (Vec3& p : b.out.editPositions()) p = at + Vec3(p.x() * std::cos(a) + p.z() * std::sin(a), p.y(), -p.x() * std::sin(a) + p.z() * std::cos(a));
               return std::move(b.out);
           },
           .usesTime = [](const ParamMap&) { return true; }});
}

}  // namespace ff::nodes
