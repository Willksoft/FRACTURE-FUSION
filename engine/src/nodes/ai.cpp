// Nodos que usan modelos de IA pequeños: quitar el fondo, medir la profundidad y ampliar.
#include "ai/net.h"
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
ai::Tensor compute(CookContext& c, const ai::Net& net, ai::Tensor input) {
    return guarded(c, [&] { return net.run(std::move(input), c.stopToken()); });
}

Geometry deliver(CookContext& c, Picture p) {
    c.checkCancelled();
    Geometry g;
    g.picture = std::make_shared<const Picture>(std::move(p));
    return g;
}

/// Color como se ve en pantalla, de 0 a 1 y sin la opacidad.
Vec3 seen(const Vec4& c) {
    return (c.head<3>() / std::max(c.w(), 1e-6f)).cwiseMax(0.f).cwiseMin(1.f).array().pow(1 / 2.2f);
}

/// Media de cada punto con los que tiene a `r` o menos, sin salirse. Tarda lo mismo con cualquier radio.
void average(std::vector<float>& v, int width, int height, int r) {
    const auto line = [r](auto&& get, auto&& set, int n) {
        thread_local std::vector<double> sum;
        sum.assign(size_t(n) + 1, 0);
        for (int i = 0; i < n; ++i) sum[size_t(i) + 1] = sum[size_t(i)] + double(get(i));
        for (int i = 0; i < n; ++i) {
            const int a = std::max(0, i - r), b = std::min(n, i + r + 1);
            set(i, float((sum[size_t(b)] - sum[size_t(a)]) / (b - a)));
        }
    };
    parallelFor(size_t(height), 8, [&](size_t y) {
        float* row = v.data() + y * size_t(width);
        line([&](int i) { return row[i]; }, [&](int i, float x) { row[i] = x; }, width);
    });
    parallelFor(size_t(width), 8, [&](size_t x) {
        line([&](int i) { return v[size_t(i) * size_t(width) + x]; }, [&](int i, float value) { v[size_t(i) * size_t(width) + x] = value; }, height);
    });
}

/// Ajusta una máscara borrosa a los bordes de la imagen («filtro guiado»).
std::vector<float> refined(const std::vector<float>& mask, const std::vector<float>& guide, int width, int height, int r, float smoothness) {
    const size_t n = mask.size();
    std::vector<float> meanG = guide, meanM = mask, both(n), square(n), a(n), b(n);
    for (size_t i = 0; i < n; ++i) both[i] = guide[i] * mask[i], square[i] = guide[i] * guide[i];
    for (auto* v : {&meanG, &meanM, &both, &square}) average(*v, width, height, r);
    for (size_t i = 0; i < n; ++i) {
        a[i] = (both[i] - meanG[i] * meanM[i]) / (std::max(square[i] - meanG[i] * meanG[i], 0.f) + smoothness);
        b[i] = meanM[i] - a[i] * meanG[i];
    }
    average(a, width, height, r);
    average(b, width, height, r);
    for (size_t i = 0; i < n; ++i) a[i] = std::clamp(a[i] * guide[i] + b[i], 0.f, 1.f);
    return a;
}

/// La imagen como se ve en pantalla, reducida haciendo medias.
ai::Tensor reduced(const Picture& in, int width, int height) {
    ai::Tensor out(3, height, width);
    parallelFor(size_t(height), 8, [&](size_t row) {
        const int y = int(row), y0 = int(int64_t(y) * in.height / height), y1 = std::max(y0 + 1, int(int64_t(y + 1) * in.height / height));
        for (int x = 0; x < width; ++x) {
            const int x0 = int(int64_t(x) * in.width / width), x1 = std::max(x0 + 1, int(int64_t(x + 1) * in.width / width));
            Vec3 sum = Vec3::Zero();
            for (int j = y0; j < y1; ++j)
                for (int i = x0; i < x1; ++i) sum += seen(in.at(i, j)) * std::clamp(in.at(i, j).w(), 0.f, 1.f);
            for (int k = 0; k < 3; ++k) out.plane(k)[row * size_t(width) + size_t(x)] = sum[k] / float((y1 - y0) * (x1 - x0));
        }
    });
    return out;
}

/// Resta los valores medios de las fotos con las que aprendieron los modelos.
ai::Tensor normalized(ai::Tensor t) {
    constexpr float middle[] = {0.485f, 0.456f, 0.406f}, spread[] = {0.229f, 0.224f, 0.225f};
    for (int k = 0; k < 3; ++k)
        for (size_t i = 0; i < t.area(); ++i) t.plane(k)[i] = (t.plane(k)[i] - middle[k]) / spread[k];
    return t;
}

std::vector<float> enlarged(const ai::Tensor& small, int width, int height) {
    std::vector<float> out(size_t(width) * size_t(height));
    parallelFor(size_t(height), 8, [&](size_t y) {
        const auto place = [](int i, int n, int from) { return std::clamp((float(i) + 0.5f) * float(from) / float(n) - 0.5f, 0.f, float(from - 1)); };
        const float v = place(int(y), height, small.height);
        const int j = std::min(int(v), small.height - 2);
        for (int x = 0; x < width; ++x) {
            const float u = place(x, width, small.width);
            const int i = std::min(int(u), small.width - 2);
            const float *p = small.values.data() + size_t(j) * size_t(small.width) + size_t(i), *q = p + small.width;
            const float up = p[0] + (p[1] - p[0]) * (u - float(i)), down = q[0] + (q[1] - q[0]) * (u - float(i));
            out[y * size_t(width) + size_t(x)] = up + (down - up) * (v - float(j));
        }
    });
    return out;
}

std::vector<float> brightness(const Picture& in) {
    std::vector<float> out(in.color.size());
    parallelFor(out.size(), 4096, [&](size_t i) { out[i] = seen(in.color[i]).dot(Vec3(0.299f, 0.587f, 0.114f)); });
    return out;
}

Geometry cutout(CookContext& c) {
    const Picture& in = picture(c);
    constexpr int kSide = 320;  // el tamaño con el que aprendió el modelo
    ai::Tensor small = reduced(in, kSide, kSide);
    const float top = std::max(*std::max_element(small.values.begin(), small.values.end()), 1e-6f);
    for (float& v : small.values) v /= top;
    const ai::Tensor found = compute(c, *ai::Net::shared("fondo"), normalized(std::move(small)));
    const auto [low, high] = std::minmax_element(found.values.begin(), found.values.end());
    const float from = *low, range = *high - *low;
    if (*high < 0.3f) c.warn("La IA no distingue ningún objeto en esta imagen");
    std::vector<float> mask = enlarged(found, in.width, in.height);
    for (float& v : mask) v = range > 1e-6f ? std::clamp((v - from) / range, 0.f, 1.f) : 0.f;
    c.checkCancelled();
    if (c.getBool("refine")) mask = refined(mask, brightness(in), in.width, in.height, std::max(1, std::max(in.width, in.height) * 4 / kSide), 1e-3f);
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
    // El lado corto a 256, como aprendió el modelo, y los dos múltiplos de 32.
    const float shrink = 256.f / float(std::min(in.width, in.height));
    const auto side = [&](int n) { return std::clamp(int(std::lround(float(n) * shrink / 32)) * 32, 256, 640); };
    const ai::Tensor found = compute(c, *ai::Net::shared("profundidad"), normalized(reduced(in, side(in.width), side(in.height))));
    const auto [low, high] = std::minmax_element(found.values.begin(), found.values.end());
    std::vector<float> close = enlarged(found, in.width, in.height);
    const float from = *low, range = std::max(*high - *low, 1e-6f);
    for (float& v : close) v = std::clamp((v - from) / range, 0.f, 1.f);
    c.checkCancelled();
    if (c.getBool("refine")) close = refined(close, brightness(in), in.width, in.height, std::max(1, std::max(in.width, in.height) / 100), 1e-4f);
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
            colors[at] = seen(in.color[from]);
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
