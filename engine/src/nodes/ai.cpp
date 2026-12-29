// Nodos que usan modelos de IA pequeños: quitar el fondo, medir la profundidad y ampliar.
#include "ai/vision.h"
#include "ff/ai.h"
#include "nodes/nodes.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>

namespace ff::nodes {
namespace {

const Picture& picture(const CookContext& c) {
    if (const auto& p = c.input(0).picture) return *p;
    throw CookError("Aquí hace falta una imagen. Para convertir una escena en imagen, usa «Renderizar escena»");
}

/// Si se interrumpe el cálculo, no es un error del nodo.
template <class F>
auto guarded(CookContext& c, F&& f) {
    try {
        return f();
    } catch (const std::runtime_error&) {
        c.checkCancelled();
        throw;
    }
}

Geometry deliver(CookContext& c, Picture p) {
    c.checkCancelled();
    Geometry g;
    g.picture = std::make_shared<const Picture>(std::move(p));
    return g;
}

Geometry cutout(CookContext& c) {
    const Picture& in = picture(c);
    float confidence = 1;
    const std::vector<float> mask = guarded(c, [&] { return ai::objectMask(in, c.getBool("refine"), c.stopToken(), &confidence); });
    if (confidence < 0.3f) c.warn("La IA no distingue ningún objeto en esta imagen");
    c.checkCancelled();
    // Más dureza: la zona de paso entre objeto y fondo se estrecha.
    const float steep = 1 / std::max(1e-3f, 1 - float(c.getFloat("hardness")));
    const auto shift = float(c.getFloat("grow")) * 0.5f;
    const bool inverted = c.getBool("invert"), onlyMask = c.getString("result") == "mask";
    Picture out = in;
    parallelFor(out.color.size(), 4096, [&](size_t i) {
        float m = std::clamp((mask[i] - 0.5f + shift) * steep + 0.5f, 0.f, 1.f);
        if (inverted) m = 1 - m;
        if (onlyMask) out.color[i] = Vec4(m, m, m, 1);
        else out.color[i] *= m;
    });
    return deliver(c, std::move(out));
}

Geometry upscale(CookContext& c) {
    return deliver(c, guarded(c, [&] { return upscaled(picture(c), c.getString("times") == "4" ? 4 : 2, c.stopToken()); }));
}

/// Mapa de cercanía de 0 (lo más lejano) a 1, a partir de una foto.
Geometry depth(CookContext& c) {
    const Picture& in = picture(c);
    const std::vector<float> close = guarded(c, [&] { return ai::closeness(in, c.getBool("refine"), c.stopToken()); });
    c.checkCancelled();
    const float nearest = float(c.getFloat("from")), farthest = std::max(float(c.getFloat("to")), nearest * 1.001f);
    const bool map = c.getString("result") == "map";
    Picture out = in;
    out.depth.resize(out.color.size());
    parallelFor(close.size(), 4096, [&](size_t i) {
        // El modelo da lo contrario de la distancia.
        out.depth[i] = 1 / (1 / farthest + close[i] * (1 / nearest - 1 / farthest));
        if (map) out.color[i] = Vec4(close[i], close[i], close[i], 1);
    });
    return deliver(c, std::move(out));
}

/// Malla con la forma y los colores de una imagen que trae la distancia.
Geometry relief(CookContext& c) {
    const Picture& in = picture(c);
    if (in.depth.empty()) throw CookError("A esta imagen le falta la distancia. Conecta antes «Profundidad (IA)»");
    const int columns = std::clamp(c.getInt("columns"), 2, std::max(2, in.width)), rows = std::max(2, int(std::lround(double(columns) * in.height / in.width)));
    const float wide = 2 * std::tan(float(c.getFloat("fov")) * 0.0174533f / 2), tall = wide * float(in.height) / float(in.width);
    const auto tear = float(c.getFloat("tear"));
    const auto count = size_t(columns) * size_t(rows);
    std::vector<Vec3> points(count), colors(count);
    std::vector<float> distance(count);
    std::vector<char> valid(count);
    float middle = 0;
    size_t found = 0;
    for (int r = 0; r < rows; ++r)
        for (int k = 0; k < columns; ++k) {
            const float u = (float(k) + 0.5f) / float(columns), v = (float(r) + 0.5f) / float(rows);
            const size_t from = in.index(std::min(int(u * float(in.width)), in.width - 1), std::min(int(v * float(in.height)), in.height - 1)), at = size_t(r) * size_t(columns) + size_t(k);
            const float d = in.depth[from], alpha = in.color[from].w();
            distance[at] = d;
            valid[at] = std::isfinite(d) && d > 0 && alpha > 0.5f;
            if (!valid[at]) continue;
            points[at] = Vec3((u - 0.5f) * wide * d, (0.5f - v) * tall * d, -d);
            colors[at] = ai::seen(in.color[from]);
            middle += d, ++found;
        }
    if (!found) throw CookError("La imagen está vacía: no hay nada que convertir en relieve");
    middle /= float(found);
    // Solo quedan los puntos que se usan en alguna cara.
    std::vector<int32_t> number(count, -1), starts{0}, vertices;
    std::vector<Vec3> kept, paint;
    const auto use = [&](size_t i) {
        if (number[i] < 0) {
            number[i] = int32_t(kept.size());
            kept.emplace_back(points[i] + Vec3(0, 0, middle));
            paint.push_back(colors[i]);
        }
        vertices.push_back(number[i]);
    };
    for (int r = 0; r + 1 < rows; ++r)
        for (int k = 0; k + 1 < columns; ++k) {
            const size_t a = size_t(r) * size_t(columns) + size_t(k), corner[4] = {a, a + size_t(columns), a + size_t(columns) + 1, a + 1};
            float low = INFINITY, high = 0;
            bool whole = true;
            for (size_t i : corner) whole = whole && valid[i], low = std::min(low, distance[i]), high = std::max(high, distance[i]);
            // Donde la distancia salta, la malla se corta en vez de estirarse.
            if (!whole || high > low * (1 + tear)) continue;
            for (size_t i : corner) use(i);
            starts.push_back(int32_t(vertices.size()));
        }
    Geometry g = Geometry::fromPolygons(std::move(kept), std::move(starts), std::move(vertices));
    g.points.edit<float>(attr::paintAmount).assign(paint.size(), 1.f);
    g.points.edit<Vec3>(attr::paint) = std::move(paint);
    return g;
}

}  // namespace

void registerAi(Registry& registry) {
    registry.add({.id = "image_cutout", .label = "Quitar fondo (IA)", .category = category::compose,
                  .description = "Encuentra el objeto o la persona principal y vuelve transparente lo demás. Se calcula en este equipo, sin internet.",
                  .inputs = {{"Imagen"}},
                  .params = {ParamSpec::choice("result", "Entrega", {{"cut", "La imagen recortada"}, {"mask", "Solo la máscara"}})
                                 .tip("La máscara sirve para limitar cualquier otro nodo de imagen."),
                             ParamSpec::boolean("refine", "Ajustar a los bordes", true), ParamSpec::real("hardness", "Dureza del borde", 0.3, 0, 1).limits(0, 1),
                             ParamSpec::real("grow", "Ensanchar", 0, -0.9, 0.9).limits(-1, 1), ParamSpec::boolean("invert", "Quitar el objeto y dejar el fondo", false)},
                  .cook = cutout});
    registry.add({.id = "image_upscale", .label = "Ampliar (IA)", .category = category::compose,
                  .description = "Agranda la imagen con los bordes nítidos. Permite renderizar en pequeño y entregar en grande. Se calcula en este equipo, sin internet.",
                  .inputs = {{"Imagen"}},
                  .params = {ParamSpec::choice("times", "Cuánto", {{"2", "El doble"}, {"4", "Cuatro veces"}})
                                 .tip("Tarda lo mismo en los dos casos. Inventa detalle: con fotos muy pequeñas o textos puede equivocarse.")},
                  .cook = upscale});
    registry.add({.id = "image_depth", .label = "Profundidad (IA)", .category = category::compose,
                  .description = "Calcula a qué distancia está cada cosa en una foto o un vídeo. Sirve para «Niebla por distancia», para «Enfoque por distancia», para componer por distancia y para «Foto a relieve 3D». "
                                 "Se calcula en este equipo, sin internet.",
                  .inputs = {{"Imagen"}},
                  .params = {ParamSpec::choice("result", "Entrega", {{"image", "La imagen, con su distancia"}, {"map", "El mapa: claro, cerca; oscuro, lejos"}}),
                             ParamSpec::real("from", "Lo más cercano (m)", 2, 0.1, 20).limits(0.001, 1e6).tip("La IA sabe qué está delante de qué, pero no cuántos metros hay: se dicen aquí."),
                             ParamSpec::real("to", "Lo más lejano (m)", 8, 1, 200).limits(0.002, 1e6), ParamSpec::boolean("refine", "Ajustar a los bordes", true)},
                  .cook = depth});
    registry.add({.id = "image_relief", .label = "Foto a relieve 3D", .category = category::compose,
                  .description = "Convierte en malla con color una imagen que trae la distancia: una foto con «Profundidad (IA)» o un render. Permite mover un poco la cámara dentro de una foto.",
                  .inputs = {{"Imagen con distancia"}},
                  .params = {ParamSpec::integer("columns", "Puntos a lo ancho", 400, 50, 1000).limits(2, 4000), ParamSpec::real("fov", "Ángulo de la cámara (grados)", 55, 15, 100).limits(1, 170),
                             ParamSpec::real("tear", "Cortar los saltos de más de", 0.3, 0.01, 1).limits(0.001, 1000).tip("Parte de la distancia. Con un valor grande, la malla queda entera y estirada.")},
                  .cook = relief});
}

}  // namespace ff::nodes
