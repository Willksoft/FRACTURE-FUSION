#include "ff/paint.h"

#include "ff/texture.h"
#include "nodes/nodes.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>

namespace ff::nodes {
namespace {

std::string attributeOf(const std::string& kind, int bone) {
    return kind == "bone" ? boneAttribute(bone) : std::string(kind == "pin" ? attr::pin : kMask);
}

Geometry paint(CookContext& c) {
    Geometry g = c.input(0);
    if (g.primCount() == 0) throw CookError("Hace falta una malla con caras");
    const std::vector<Stroke> strokes = parseStrokes(c.getString("strokes"));
    const std::string& kind = c.getString("kind");
    // Los lugares de la pintura son los de reposo: aquí quedan anotados para lo que venga después.
    keepRest(g);
    const std::vector<Vec3> rest = *g.points.find<Vec3>(attr::rest);
    const std::vector<Vec3> normals = [&] {
        Geometry still = g;
        still.editPositions() = rest;
        return pointNormals(still);
    }();
    bool missed = false;
    const auto each = [&](const auto& apply) {
        for (const Stroke& s : strokes) {
            c.checkCancelled();
            const std::vector<float> w = s.weights(rest, normals);
            missed |= std::none_of(w.begin(), w.end(), [](float v) { return v > 0; });
            for (size_t i = 0; i < w.size(); ++i)
                if (w[i] > 0) apply(s, i, w[i] * s.strength);
        }
    };
    if (kind == "color") {
        auto& color = g.points.edit<Vec3>(attr::paint);
        auto& amount = g.points.edit<float>(attr::paintAmount);
        each([&](const Stroke& s, size_t i, float w) {
            color[i] = color[i] * (1 - w) + (s.erase ? Vec3(Vec3::Zero()) : Vec3(s.color * w));
            amount[i] = amount[i] * (1 - w) + (s.erase ? 0 : w);
        });
    } else if (kind == "raise") {
        const std::vector<Vec3> now = pointNormals(g);
        const auto height = float(c.getFloat("height"));
        auto& p = g.editPositions();
        each([&](const Stroke& s, size_t i, float w) { p[i] += now[i] * (s.erase ? -height * w : height * w); });
    } else {
        auto& mask = g.points.edit<float>(attributeOf(kind, c.getInt("bone")));
        each([&](const Stroke& s, size_t i, float w) { mask[i] += ((s.erase ? 0.f : 1.f) - mask[i]) * w; });
        // «Sujeto» es cualquier valor distinto de 0; el borde difuminado del pincel no cuenta.
        if (kind == "pin")
            for (float& v : mask) v = v >= 0.5f ? 1.f : 0.f;
    }
    if (missed) c.warn("La malla tiene los puntos demasiado separados para este pincel. Pon antes «Subdividir» o «Remallar»");
    return g;
}

}  // namespace

ParamSpec maskedParam() {
    return ParamSpec::boolean("masked", "Solo donde está pintado", false).tip("Usa la máscara de un nodo «Pintar» que esté antes.");
}

std::vector<float> maskOf(const CookContext& c, const Geometry& g) {
    if (!c.getBool("masked")) return {};
    const auto* found = g.points.find<float>(kMask);
    if (!found) throw CookError("La malla no trae ninguna máscara. Pon antes un nodo «Pintar» en modo «Máscara»");
    std::vector<float> out = *found;
    for (float& v : out) v = std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
    return out;
}

void registerPaint(Registry& registry) {
    registry.add({.id = "paint", .label = "Pintar", .category = category::modify,
                  .description = "Pinta sobre la malla con el ratón. Selecciona este nodo y arrastra en la vista 3D; con Ctrl se borra. "
                                 "La pintura va por puntos: cuantos más tenga la malla, más fina.",
                  .inputs = {{"Malla"}},
                  .params = {ParamSpec::choice("kind", "Qué se pinta", {{"color", "Color"}, {"mask", "Máscara"}, {"raise", "Relieve"},
                                                                       {"bone", "Peso de un hueso"}, {"pin", "Puntos sujetos"}})
                                 .tip("Color: se ve en la vista y en el render. Máscara: dónde actúan «Ruido», «Suavizar», «Dispersar puntos» e «Hierba y pelo». "
                                      "Relieve: sube la superficie, o la hunde con Ctrl. Peso de un hueso: qué parte sigue solo a ese hueso en «Mover con huesos». "
                                      "Puntos sujetos: los que no caen en «Tela» y «Cuerpos blandos»."),
                             ParamSpec::real("radius", "Tamaño del pincel", 0.15, 0.01, 1).limits(1e-4, 1e4).tip("También con las teclas [ y ] en la vista."),
                             ParamSpec::real("strength", "Fuerza", 1, 0, 1).limits(0, 1),
                             ParamSpec::real("hardness", "Dureza del borde", 0.4, 0, 1).limits(0, 1),
                             ParamSpec::vector("color", "Color", Vec3(0.85f, 0.22f, 0.12f), 0, 1).limits(0, 1),
                             ParamSpec::real("height", "Altura del relieve", 0.05, 0, 0.5).limits(-1e4, 1e4),
                             ParamSpec::integer("bone", "Hueso", 1, 1, 20).limits(1, 100000).tip("El 1 es el primero de la primera cadena."),
                             ParamSpec::choice("mirror", "Simetría", {{"none", "No"}, {"x", "De izquierda a derecha (X)"},
                                                                     {"y", "De arriba abajo (Y)"}, {"z", "De delante atrás (Z)"}}),
                             ParamSpec::drawn("strokes", "Pintura")},
                  .cook = paint});
}

}  // namespace ff::nodes
