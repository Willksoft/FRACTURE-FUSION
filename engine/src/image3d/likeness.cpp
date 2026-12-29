#include "ff/likeness.h"

#include "compositing.h"
#include "image3d/raster.h"
#include "image3d/silhouette.h"
#include "parallel.h"
#include "words.h"

#include <array>
#include <cmath>
#include <cstdio>

namespace ff::likeness {
namespace {

using namespace image3d;

std::string decimal(double v, int digits) {
    char text[48];
    std::snprintf(text, sizeof text, "%.*f", digits, v);
    std::string s = text;
    if (const size_t dot = s.find('.'); dot != std::string::npos) s[dot] = ',';
    if (s.find_first_not_of("-0,") == std::string::npos && s[0] == '-') s.erase(0, 1);
    return s;
}
std::string hex(const Vec3& c) {
    char text[8];
    const auto b = [](float x) { return unsigned(std::lround(std::clamp(x, 0.f, 1.f) * 255)); };
    std::snprintf(text, sizeof text, "#%02x%02x%02x", b(c.x()), b(c.y()), b(c.z()));
    return text;
}

/// Tramos de una zona en los ejes del modelo: «X de 0,1 a 0,2 y Y de 0,4 a 0,5».
std::string place(View view, const Vec2& from, const Vec2& to, int digits) {
    const auto range = [&](const char* axis, float a, float b) { return std::string(axis) + " de " + decimal(double(std::min(a, b)), digits) + " a " + decimal(double(std::max(a, b)), digits); };
    switch (view) {
        case View::Front: return range("X", from.x(), to.x()) + ", " + range("Y", from.y(), to.y());
        case View::Back: return range("X", -from.x(), -to.x()) + ", " + range("Y", from.y(), to.y());
        case View::Right: return range("Z", -from.x(), -to.x()) + ", " + range("Y", from.y(), to.y());
        case View::Left: return range("Z", from.x(), to.x()) + ", " + range("Y", from.y(), to.y());
        case View::Top: return range("X", from.x(), to.x()) + ", " + range("Z", -from.y(), -to.y());
    }
    return {};
}

/// La imagen y el modelo en el mismo lienzo.
struct Canvas {
    int width = 0, height = 0;
    std::vector<uint8_t> reference, model;
    std::vector<Vec3> referenceColor, modelColor;
    size_t index(int x, int y) const { return size_t(y) * size_t(width) + size_t(x); }
};

std::vector<uint8_t> outlineOf(const std::vector<uint8_t>& mask, int w, int h) {
    std::vector<uint8_t> out(mask.size(), 0);
    const auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && mask[size_t(y) * size_t(w) + size_t(x)]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (in(x, y)) out[size_t(y) * size_t(w) + size_t(x)] = !in(x - 1, y) || !in(x + 1, y) || !in(x, y - 1) || !in(x, y + 1);
    return out;
}

double iou(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    size_t both = 0, any = 0;
    for (size_t i = 0; i < a.size(); ++i) both += a[i] && b[i], any += a[i] || b[i];
    return any ? double(both) / double(any) : 0;
}

Vec3 heat(float t) {
    static const std::array<Vec3, 5> stops{Vec3(0.06f, 0.05f, 0.12f), Vec3(0.35f, 0.09f, 0.43f), Vec3(0.78f, 0.2f, 0.3f), Vec3(0.97f, 0.55f, 0.1f), Vec3(0.99f, 0.95f, 0.6f)};
    t = std::clamp(t, 0.f, 1.f) * 4;
    const int i = std::min(int(t), 3);
    return stops[size_t(i)] + (stops[size_t(i) + 1] - stops[size_t(i)]) * (t - float(i));
}

Image sheetOf(const Canvas& c, const Plane& difference, const Report& r, float gain) {
    // Cuatro cuadros con lo que es cada uno encima: en fila o, si el objeto es ancho, de dos en dos.
    const int gap = 8, header = std::max(22, c.height / 16), footer = header, pane = c.width;
    const int columns = c.width > 1.4f * float(c.height) ? 2 : 4, lines = 4 / columns;
    const int width = columns * pane + (columns + 1) * gap, height = lines * (c.height + header) + footer;
    const auto left = [&](int k) { return gap + k % columns * (pane + gap); };
    const auto top = [&](int k) { return k / columns * (c.height + header); };
    std::vector<Vec3> out(size_t(width) * size_t(height), Vec3::Constant(0.11f));
    const auto reference = outlineOf(c.reference, c.width, c.height), model = outlineOf(c.model, c.width, c.height);
    const auto near_ = [&](const std::vector<uint8_t>& line, int x, int y) {
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx)
                if (x + dx < c.width && y + dy < c.height && line[c.index(x + dx, y + dy)]) return true;
        return false;
    };
    const Vec3 paper = Vec3::Constant(0.2f);
    for (int y = 0; y < c.height; ++y)
        for (int x = 0; x < c.width; ++x) {
            const size_t i = c.index(x, y);
            const Vec3 a = c.reference[i] ? c.referenceColor[i] : paper, b = c.model[i] ? toDisplay(toLinear(c.modelColor[i]) * gain) : paper;
            Vec3 both = (a + b) * 0.35f;
            if (near_(model, x, y)) both = Vec3(0.3f, 1, 0.35f);
            if (near_(reference, x, y)) both = Vec3(1, 0.25f, 0.25f);
            Vec3 d = paper;
            if (c.reference[i] && c.model[i]) d = heat(difference.v[i] / 60);
            else if (c.reference[i]) d = Vec3(1, 0.25f, 0.25f);
            else if (c.model[i]) d = Vec3(0.3f, 1, 0.35f);
            const std::array<Vec3, 4> panes{a, b, both, d};
            for (int k = 0; k < 4; ++k) out[size_t(top(k) + header + y) * size_t(width) + size_t(left(k) + x)] = panes[size_t(k)];
        }
    const auto write = [&](const std::string& text, const Vec2& at, float size, float align, const Vec3& color) {
        const auto cover = drawText(text, width, height, at, size, align);
        for (size_t i = 0; i < out.size(); ++i) out[i] += (color - out[i]) * cover[i];
    };
    const std::array<const char*, 4> titles{"Imagen", "Modelo", "Rojo: imagen. Verde: modelo", "Diferencia de color"};
    const float letter = std::min(0.62f * float(header), float(pane) / 14);
    for (int k = 0; k < 4; ++k) write(titles[size_t(k)], Vec2(float(left(k)) + float(pane) / 2, float(top(k)) + float(header) / 2), letter, 0.5f, Vec3::Constant(0.92f));
    write("Silueta " + decimal(r.silhouette, 3) + "   borde " + decimal(r.edge, 2) + " %   color " + decimal(r.color, 1), Vec2(float(width) / 2, float(height - footer / 2)), letter, 0.5f, Vec3::Constant(0.92f));
    Image image;
    image.width = width, image.height = height;
    image.rgba.resize(out.size() * 4);
    for (size_t i = 0; i < out.size(); ++i) {
        for (int k = 0; k < 3; ++k) image.rgba[4 * i + size_t(k)] = uint8_t(std::lround(std::clamp(out[i][k], 0.f, 1.f) * 255));
        image.rgba[4 * i + 3] = 255;
    }
    return image;
}

}  // namespace

std::optional<View> viewNamed(std::string_view name) {
    const std::string n = words::plain(name);
    if (n == "frente" || n == "delante" || n == "adelante" || n == "front") return View::Front;
    if (n == "lado" || n == "side" || n == "derecha" || n == "right") return View::Right;
    if (n == "izquierda" || n == "left") return View::Left;
    if (n == "atras" || n == "detras" || n == "espalda" || n == "back") return View::Back;
    if (n == "techo" || n == "arriba" || n == "top") return View::Top;
    return {};
}

const char* nameOf(View view) {
    switch (view) {
        case View::Front: return "frente";
        case View::Right: return "lado";
        case View::Left: return "izquierda";
        case View::Back: return "atrás";
        case View::Top: return "techo";
    }
    return "";
}

Report compare(const Picture& picture, const Geometry& model, const Options& o, std::stop_token stop) {
    const auto check = [&] {
        if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el cálculo");
    };
    if (model.primCount() == 0) throw std::runtime_error("El modelo no tiene caras: no hay nada que comparar");
    const Cutout cut = cutOut(picture, o.cut, "La imagen", stop, [](const std::string&) {});
    check();
    const TriMesh mesh = triangulate(model);
    Bounds box;
    for (const int32_t v : model.vertices()) box.expand(model.positions()[size_t(v)]);
    const Vec3 size = box.size();
    const Ortho sides = Ortho::around(o.view, box, 1, 0);
    const float modelWide = size.dot(sides.right.cwiseAbs()), modelTall = size.dot(sides.up.cwiseAbs());
    if (!(modelWide > 0) || !(modelTall > 0)) throw std::runtime_error("El modelo es plano visto desde ese lado");

    const int tall = std::clamp(o.pixels, 64, 2000);
    const float zoom = float(tall) / cut.objectHeight(), wide = cut.objectWidth() * zoom;
    const int margin = std::max(6, tall / 16);
    Canvas c;
    c.height = tall + 2 * margin;
    c.width = int(std::ceil(std::max(wide, std::min(modelWide / modelTall * float(tall), 3 * std::max(wide, float(tall)))))) + 2 * margin;
    c.reference.assign(size_t(c.width) * size_t(c.height), 0);
    c.referenceColor.assign(c.reference.size(), Vec3::Zero());
    const float left = (float(c.width) - wide) / 2;
    parallelFor(size_t(c.height), 8, [&](size_t y) {
        for (int x = 0; x < c.width; ++x) {
            const float u = (float(x) + 0.5f - left) / wide, v = (float(y) + 0.5f - float(margin)) / float(tall);
            const float px = u * cut.objectWidth() + Cutout::kMargin - 0.5f, py = v * cut.objectHeight() + Cutout::kMargin - 0.5f;
            if (px < 0 || py < 0 || px > float(cut.width - 1) || py > float(cut.height - 1) || cut.distance.sample(px, py) <= 0) continue;
            Vec3 sum = Vec3::Zero();
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 3; ++i) sum += cut.sample(u + (float(i) - 1) / 3 / wide, v + (float(j) - 1) / 3 / float(tall));
            const size_t at = c.index(x, int(y));
            c.reference[at] = 1, c.referenceColor[at] = sum / 9;
        }
    });

    // La foto no dice cuántos metros mide: se igualan los altos y el pie, y después se busca el
    // encaje fino, para no culpar a la forma de un corrimiento.
    struct Fit {
        float scale = 1, dx = 0, dy = 0;
    };
    const auto camera = [&](const Fit& f) {
        Ortho q = sides;
        q.step = modelTall / float(tall) * f.scale;
        q.width = c.width, q.height = c.height;
        const float middle = box.center().dot(q.right), foot = box.center().dot(q.up) - modelTall / 2;
        q.left = middle - (float(c.width) / 2 + f.dx) * q.step;
        q.top = foot + (float(margin + tall) + f.dy) * q.step;
        return q;
    };
    Seen seen;
    const auto draw = [&](const Fit& f) {
        seen = rasterize(model.positions(), mesh.tris, camera(f));
        c.model.resize(seen.tri.size());
        for (size_t i = 0; i < seen.tri.size(); ++i) c.model[i] = seen.tri[i] >= 0;
        return iou(c.reference, c.model);
    };
    Fit best;
    double score = draw(best);
    for (float step = 0.024f; step > 0.002f; step /= 2) {
        check();
        for (int k = 0; k < 3; ++k)
            for (const float side : {-1.f, 1.f}) {
                Fit next = best;
                if (k == 0) next.scale = std::clamp(next.scale * (1 + side * step), 0.94f, 1.06f);
                if (k == 1) next.dx += side * step * float(tall);
                if (k == 2) next.dy = std::clamp(next.dy + side * step * float(tall), -0.05f * float(tall), 0.05f * float(tall));
                if (const double s = draw(next); s > score + 1e-5) score = s, best = next;
            }
    }
    draw(best);
    const Ortho view = camera(best);
    c.modelColor = surfaceColors(model, mesh, seen);
    check();

    Report r;
    r.silhouette = score;
    r.metersPerPixel = double(view.step);
    r.wider = double(modelWide / modelTall) / double(wide / float(tall));
    std::vector<float> toReference, toModel;
    const auto lineA = outlineOf(c.reference, c.width, c.height), lineB = outlineOf(c.model, c.width, c.height);
    nearestMarked(lineA, c.width, c.height, toReference);
    nearestMarked(lineB, c.width, c.height, toModel);
    double sumA = 0, sumB = 0, countA = 0, countB = 0;
    for (size_t i = 0; i < lineA.size(); ++i) {
        if (lineA[i]) sumA += std::sqrt(double(std::min(toModel[i], 1e8f))), ++countA;
        if (lineB[i]) sumB += std::sqrt(double(std::min(toReference[i], 1e8f))), ++countB;
    }
    r.edge = (sumA / std::max(countA, 1.0) + sumB / std::max(countB, 1.0)) / 2 / tall * 100;

    // Color: la exposición de la foto se descuenta antes de comparar.
    std::vector<float> ratios;
    for (size_t i = 0; i < c.model.size(); ++i)
        if (c.model[i] && c.reference[i]) {
            const Vec3 weights(0.2126f, 0.7152f, 0.0722f);
            ratios.push_back((toLinear(c.referenceColor[i]).dot(weights) + 0.01f) / (toLinear(c.modelColor[i]).dot(weights) + 0.01f));
        }
    if (!ratios.empty()) {
        std::nth_element(ratios.begin(), ratios.begin() + int64_t(ratios.size() / 2), ratios.end());
        r.gain = std::clamp(double(ratios[ratios.size() / 2]), 0.4, 2.5);
    }
    Plane difference(c.width, c.height);
    const int cell = std::max(4, tall / 14), digits = modelTall < 0.3f ? 3 : 2;
    const auto point = [&](float x, float y) { return Vec2(view.left + x * view.step, view.top - y * view.step); };
    for (int y0 = 0; y0 < c.height; y0 += cell)
        for (int x0 = 0; x0 < c.width; x0 += cell) {
            const int x1 = std::min(x0 + cell, c.width), y1 = std::min(y0 + cell, c.height);
            Vec3 a = Vec3::Zero(), b = Vec3::Zero(), showA = a, showB = b;
            float n = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const size_t i = c.index(x, y);
                    if (!c.reference[i] || !c.model[i]) continue;
                    const Vec3 lit = toDisplay(toLinear(c.modelColor[i]) * float(r.gain)).cwiseMin(1.f);
                    a += toLab(c.referenceColor[i]), b += toLab(lit), showA += c.referenceColor[i], showB += c.modelColor[i], ++n;
                }
            if (n < 0.3f * float(cell * cell)) continue;
            Tint t;
            t.difference = double((a - b).norm() / n);
            t.reference = showA / n, t.model = showB / n;
            t.center = point(float(x0 + x1) / 2, float(y0 + y1) / 2);
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) difference.at(x, y) = float(t.difference);
            r.tints.push_back(std::move(t));
        }
    for (const Tint& t : r.tints) r.color += t.difference / double(r.tints.size());
    std::stable_sort(r.tints.begin(), r.tints.end(), [](const Tint& a, const Tint& b) { return a.difference > b.difference; });
    if (r.tints.size() > 6) r.tints.resize(6);
    for (Tint& t : r.tints) {
        const Vec2 half = Vec2::Constant(float(cell) / 2 * view.step);
        t.text = place(o.view, t.center - half, t.center + half, digits) + ": en la imagen " + hex(t.reference) + ", en el modelo " + hex(t.model) + " (ΔE " + decimal(t.difference, 0) + ")";
    }

    // Trozos que sobran o faltan, de más de medio punto por ciento de grosor.
    const double area = double(std::count(c.reference.begin(), c.reference.end(), uint8_t(1)));
    std::vector<uint8_t> empty(c.reference.size());
    for (size_t i = 0; i < empty.size(); ++i) empty[i] = !c.reference[i];
    std::vector<int32_t> sizes;
    const auto gaps = islands(empty, c.width, c.height, sizes);
    for (const bool missing : {true, false}) {
        std::vector<uint8_t> rest(c.reference.size()), kept(rest.size());
        for (size_t i = 0; i < rest.size(); ++i) rest[i] = missing ? c.reference[i] && !c.model[i] : c.model[i] && !c.reference[i];
        std::vector<uint8_t> outside(rest.size());
        for (size_t i = 0; i < rest.size(); ++i) outside[i] = !rest[i];
        std::vector<float> depth;
        nearestMarked(outside, c.width, c.height, depth);
        const float least = std::max(1.5f, 0.004f * float(tall));
        for (size_t i = 0; i < rest.size(); ++i) kept[i] = rest[i] && depth[i] >= least * least;
        const auto label = islands(kept, c.width, c.height, sizes);
        struct Patch {
            int x0 = 1 << 30, y0 = 1 << 30, x1 = 0, y1 = 0;
            float deepest = 0;
            bool hole = false;
        };
        std::vector<Patch> patches(sizes.size());
        for (int y = 0; y < c.height; ++y)
            for (int x = 0; x < c.width; ++x) {
                const size_t i = c.index(x, y);
                if (label[i] < 0) continue;
                Patch& p = patches[size_t(label[i])];
                p.x0 = std::min(p.x0, x), p.x1 = std::max(p.x1, x + 1), p.y0 = std::min(p.y0, y), p.y1 = std::max(p.y1, y + 1);
                p.deepest = std::max(p.deepest, std::sqrt(depth[i]));
                p.hole = !missing && gaps[i] != gaps[0];
            }
        for (size_t k = 0; k < patches.size(); ++k) {
            const Patch& p = patches[k];
            Mismatch m;
            m.missing = missing;
            m.share = double(sizes[k]) / area;
            if (m.share < 0.0008) continue;
            const float grow = least;
            m.from = point(float(p.x0) - grow, float(p.y1) + grow), m.to = point(float(p.x1) + grow, float(p.y0) - grow);
            m.thick = double((2 * p.deepest - 1) * view.step);
            m.text = std::string(p.hole ? "El modelo tapa un hueco" : missing ? "Falta forma" : "Sobra forma") + " en " + place(o.view, m.from, m.to, digits) + ": se separa " + decimal(m.thick, digits) + " m";
            r.mismatches.push_back(std::move(m));
        }
    }
    std::stable_sort(r.mismatches.begin(), r.mismatches.end(), [](const Mismatch& a, const Mismatch& b) { return a.share > b.share; });
    if (r.mismatches.size() > 8) r.mismatches.resize(8);
    if (o.sheet) r.sheet = sheetOf(c, difference, r, float(r.gain));
    return r;
}

std::string Report::text() const {
    const auto mark = [](bool ok) { return ok ? "  (bien)" : ""; };
    std::string s = "Silueta " + decimal(silhouette, 3) + mark(silhouette >= 0.93) + "\nBorde " + decimal(edge, 2) + " % del alto" + mark(edge <= 1.5) + "\nColor " + decimal(color, 1) + " (ΔE medio)" + mark(color <= 18) + "\n";
    if (std::abs(wider - 1) > 0.02) s += "A igual alto, el modelo es un " + decimal(std::abs(wider - 1) * 100, 0) + " % más " + (wider > 1 ? "ancho" : "estrecho") + " que la imagen\n";
    if (!mismatches.empty()) s += "Contorno, de mayor a menor:\n";
    for (const Mismatch& m : mismatches) s += "  " + m.text + "\n";
    if (!tints.empty() && tints.front().difference > 12) s += "Color, de peor a mejor:\n";
    for (const Tint& t : tints)
        if (t.difference > 12) s += "  " + t.text + "\n";
    return s;
}

}  // namespace ff::likeness
