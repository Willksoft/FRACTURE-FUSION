// Las fotos, puestas sobre la malla. Se hace una sola imagen con la vista de cada uno de los
// seis lados; en cada punto se mezclan las fotos que lo ven, según lo de frente que lo miren.
#include "ff/look.h"
#include "ff/texture.h"
#include "image3d/raster.h"
#include "image3d/shape.h"
#include "parallel.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ff::image3d {
namespace {

/// Foto sin sus detalles, para lo que no se ve: conserva los tonos y un poco de grano, pero no
/// repite en la espalda la cara o el rótulo del frente.
Cutout quiet(const Cutout& c) {
    Cutout out = c;
    Plane weight(c.width, c.height);
    for (size_t i = 0; i < c.inside.size(); ++i) weight.v[i] = c.inside[i] ? 1.f : 1e-4f;
    const float sigma = 0.045f * float(std::max(c.width, c.height));
    Plane norm = weight;
    soften(norm, sigma);
    for (int k = 0; k < 3; ++k) {
        Plane p(c.width, c.height);
        for (size_t i = 0; i < p.v.size(); ++i) p.v[i] = c.color[i][k] * weight.v[i];
        soften(p, sigma);
        for (size_t i = 0; i < p.v.size(); ++i) {
            const float slow = p.v[i] / norm.v[i], detail = c.color[i][k] - slow;
            out.color[i][k] = std::clamp(slow + 0.05f * std::tanh(detail / 0.05f), 0.f, 1.f);
        }
    }
    return out;
}

/// ¿El dibujo es parecido en el centro y hacia los lados, como en un jarrón pintado? Una etiqueta o una
/// cara solo están en el centro.
bool evenPattern(const Cutout& c) {
    constexpr int kBands = 24;
    double apart = 0, contrast[2] = {};
    int used = 0;
    for (int band = 0; band < kBands; ++band) {
        std::array<std::array<double, 4>, 2> sum{};  // tono a, tono b, luz y luz al cuadrado
        std::array<double, 2> count{};
        for (int y = c.height * band / kBands; y < c.height * (band + 1) / kBands; ++y) {
            int from = c.width, to = -1;
            for (int x = 0; x < c.width; ++x)
                if (c.inside[c.distance.index(x, y)]) from = std::min(from, x), to = x;
            for (int x = from; x <= to; ++x) {
                const float s = std::abs(2 * float(x - from) / float(std::max(to - from, 1)) - 1);
                if (s > 0.8f || (s > 0.35f && s < 0.45f)) continue;
                const size_t k = s > 0.4f;
                const Vec3 lab = toLab(c.color[c.distance.index(x, y)]);
                sum[k][0] += double(lab.y()), sum[k][1] += double(lab.z()), sum[k][2] += double(lab.x()), sum[k][3] += double(lab.x()) * double(lab.x());
                ++count[k];
            }
        }
        if (count[0] < 8 || count[1] < 8) continue;
        const auto mean = [&](size_t k, size_t what) { return sum[k][what] / count[k]; };
        apart += std::hypot(mean(0, 0) - mean(1, 0), mean(0, 1) - mean(1, 1), 0.4 * (mean(0, 2) - mean(1, 2)));
        for (size_t k = 0; k < 2; ++k) contrast[k] += std::sqrt(std::max(mean(k, 3) - mean(k, 2) * mean(k, 2), 0.0));
        ++used;
    }
    if (used == 0) return false;
    const double ratio = (contrast[0] / used + 2) / (contrast[1] / used + 2);
    return apart / used < 6 && ratio > 0.55 && ratio < 1.8;
}

struct Chart {
    Ortho camera;
    Seen seen;
    std::vector<Triangle> tris;  ///< Los suyos. En la primera capa, toda la malla.
    int x = 0, y = 0;  ///< Esquina en la imagen conjunta.
};

float ramp(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

}  // namespace

void paintFrom(Geometry& mesh, const Views& views, float roughness, std::stop_token stop, bool turned, bool hollow, std::optional<Vec3> inner) {
    const Bounds box = mesh.bounds();
    const Vec3 size = box.size().cwiseMax(1e-6f);
    const TriMesh tri = triangulate(mesh);
    const std::vector<Vec3> normals = pointNormals(mesh);
    // Tan fina como la foto, sin pasar de 6 millones de puntos entre todos los lados.
    constexpr int kGap = 3;
    const float total = 2 * (size.x() * size.y() + size.z() * size.y() + size.x() * size.z());
    const float step = std::max({size.y() / views.front.objectHeight(), std::sqrt(total / 6e6f), size.maxCoeff() / 3000});
    // Orden de los lados: +X, -X, +Y, -Y, +Z, -Z. Además de repartir la imagen, dicen qué ve cada foto.
    std::vector<Chart> charts(6);
    parallelFor(6, 1, [&](size_t k) {
        const Vec3 toward = Vec3::Unit(int(k) / 2) * (k % 2 ? -1.f : 1.f);
        charts[k].camera = Ortho::around(toward, box, step, kGap);
        charts[k].tris = tri.tris;
        charts[k].seen = rasterize(mesh.positions(), tri.tris, charts[k].camera);
    });
    if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el cálculo");
    // Cada cara va al lado al que mira. Con las normales suavizadas no hay motas sueltas.
    std::vector<int32_t> chartOf(mesh.primCount());
    parallelFor(mesh.primCount(), 512, [&](size_t f) {
        Vec3 n = Vec3::Zero();
        for (const int32_t p : mesh.prim(f)) n += normals[size_t(p)];
        int axis = 0;
        n.cwiseAbs().maxCoeff(&axis);
        chartOf[f] = 2 * axis + (n[axis] < 0);
    });
    // Lo que en su lado queda detrás de otra cosa (el pecho bajo la barbilla) va a otra capa, para
    // no llevarse el color de lo de delante.
    for (int layer = 1; layer <= 3; ++layer) {
        std::vector<uint8_t> hidden(mesh.primCount(), 0);
        parallelFor(mesh.primCount(), 512, [&](size_t f) {
            const Chart& c = charts[size_t(chartOf[f])];
            if (chartOf[f] < int32_t(charts.size()) - 6 && layer > 1) return;  // ya se ve en una capa anterior
            for (const int32_t p : mesh.prim(f)) {
                const Vec3& v = mesh.positions()[size_t(p)];
                const Vec2 q = c.camera.pixel(v);
                const int i = std::clamp(int(std::lround(q.x())), 0, c.camera.width - 1), j = std::clamp(int(std::lround(q.y())), 0, c.camera.height - 1);
                if (c.seen.depth[size_t(j) * size_t(c.camera.width) + size_t(i)] - v.dot(c.camera.toward) > 0.012f * size.maxCoeff()) hidden[f] = 1;
            }
        });
        std::array<Bounds, 6> boxes;
        for (size_t f = 0; f < hidden.size(); ++f)
            if (hidden[f])
                for (const int32_t p : mesh.prim(f)) boxes[size_t(chartOf[f]) % 6].expand(mesh.positions()[size_t(p)]);
        std::array<int32_t, 6> fresh{-1, -1, -1, -1, -1, -1};
        const size_t before = charts.size();
        for (size_t k = 0; k < 6; ++k) {
            Chart c;
            if (boxes[k].valid()) {
                fresh[k] = int32_t(before + k);
                c.camera = Ortho::around(charts[k].camera.toward, boxes[k], step, kGap);
            }
            // Siempre seis por capa, aunque alguna quede vacía, para que el lado sea el resto entre seis.
            charts.push_back(std::move(c));
        }
        if (std::all_of(fresh.begin(), fresh.end(), [](int32_t v) { return v < 0; })) {
            charts.resize(before);
            break;
        }
        for (size_t t = 0; t < tri.tris.size(); ++t)
            if (const auto f = size_t(tri.sourcePrim[t]); hidden[f]) charts[size_t(fresh[size_t(chartOf[f]) % 6])].tris.push_back(tri.tris[t]);
        for (size_t f = 0; f < hidden.size(); ++f)
            if (hidden[f]) chartOf[f] = fresh[size_t(chartOf[f]) % 6];
        parallelFor(6, 1, [&](size_t k) {
            Chart& c = charts[before + k];
            if (!c.tris.empty()) c.seen = rasterize(mesh.positions(), c.tris, c.camera);
        });
    }
    // Se colocan por filas, de la más alta a la más baja.
    std::vector<size_t> order;
    for (size_t k = 0; k < charts.size(); ++k)
        if (!charts[k].seen.tri.empty()) order.push_back(k);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return charts[a].camera.height > charts[b].camera.height; });
    int width = 0, x = 0, y = 0, row = 0;
    double area = 0;
    for (const size_t k : order) width = std::max(width, charts[k].camera.width), area += double(charts[k].camera.width) * charts[k].camera.height;
    width = std::max(width, int(1.15 * std::sqrt(area)));
    for (const size_t k : order) {
        Chart& c = charts[k];
        if (x + c.camera.width > width) x = 0, y += row, row = 0;
        c.x = x, c.y = y;
        x += c.camera.width, row = std::max(row, c.camera.height);
    }
    Image atlas;
    atlas.width = width, atlas.height = y + row;
    atlas.rgba.assign(size_t(4) * size_t(width) * size_t(atlas.height), 255);

    const Cutout back = views.back ? *views.back : quiet(views.front).mirrored();
    const Cutout plain = quiet(views.front);
    const Vec3 middle = box.center();
    // Lugar en la caja del objeto, de 0 a 1, tal como sale en cada foto.
    const auto look = [&](const Cutout& c, float right, float down, float inward) {
        if (inward > 0) {  // cerca del perfil, el color se toma un poco más adentro: ahí la foto ya no se estira
            const float px = right * c.objectWidth() + Cutout::kMargin - 0.5f, py = down * c.objectHeight() + Cutout::kMargin - 0.5f;
            const float dx = c.distance.sample(px + 1, py) - c.distance.sample(px - 1, py), dy = c.distance.sample(px, py + 1) - c.distance.sample(px, py - 1);
            const float length = std::max(std::hypot(dx, dy), 1e-3f), go = inward * std::min(c.objectWidth(), c.objectHeight());
            right += dx / length * go / c.objectWidth(), down += dy / length * go / c.objectHeight();
        }
        return c.sample(right, down);
    };
    const auto visible = [&](size_t chart, const Vec3& p) {
        const Chart& c = charts[chart];
        const Vec2 q = c.camera.pixel(p);
        const int i = std::clamp(int(std::lround(q.x())), 0, c.camera.width - 1), j = std::clamp(int(std::lround(q.y())), 0, c.camera.height - 1);
        const float front = c.seen.depth[size_t(j) * size_t(c.camera.width) + size_t(i)], gap = front - p.dot(c.camera.toward), slack = 0.02f * size.maxCoeff();
        return front < -1e30f ? 1.f : 1 - ramp(slack, 2 * slack, gap);
    };
    const bool around = turned && !views.side && !views.back && evenPattern(views.front);
    // El interior no sale en las fotos: lleva el tono de lo que hay junto al borde.
    Vec3 lining = inner.value_or(Vec3::Zero());
    if (hollow && !inner) {
        std::array<std::vector<float>, 3> tones;
        const Cutout& c = views.front;
        for (int y = 0; y < c.height; ++y)
            for (int x = 0; x < c.width; ++x)
                if (const size_t at = c.distance.index(x, y); c.inside[at] && float(y - Cutout::kMargin) < 0.12f * float(c.objectHeight()))
                    for (size_t k = 0; k < 3; ++k) tones[k].push_back(c.color[at][Eigen::Index(k)]);
        for (size_t k = 0; k < 3; ++k) {
            if (tones[k].empty()) continue;
            const auto half = tones[k].begin() + std::ptrdiff_t(tones[k].size() / 2);
            std::nth_element(tones[k].begin(), half, tones[k].end());
            lining[Eigen::Index(k)] = *half;
        }
    }
    // Lo de dentro no lo ve nadie desde fuera, salvo por el lado al que da la espalda, a un grueso de pared.
    const auto within = [&](const Vec3& p, const Vec3& n) {
        for (const size_t side : {size_t(0), size_t(1), size_t(4), size_t(5)})
            if (n.dot(charts[side].camera.toward) > -0.25f && visible(side, p) > 0.5f) return false;
        return true;
    };
    const auto colorAt = [&](const Vec3& p, const Vec3& n) {
        if (hollow && !(views.top && n.y() > 0.5f) && within(p, n)) return lining;
        if (around) {
            // Hasta 60 grados se ve bien en la foto. Los otros 240 repiten eso de un lado a otro, tres veces y
            // en espejo, para que no haya costura.
            const float x = p.x() - middle.x(), z = p.z() - middle.z(), turn = std::atan2(x, z) * 180 / kPi;
            float seen_ = turn;
            if (std::abs(turn) > 60) {
                const float along = (turn > 0 ? turn - 60 : turn + 300) / 80;  // de 0 a 3
                const int lap = std::min(int(along), 2);
                const float in = along - float(lap);
                seen_ = lap % 2 ? 120 * in - 60 : 60 - 120 * in;
            }
            return look(views.front, 0.5f + std::hypot(x, z) * std::sin(seen_ * kPi / 180) / size.x(), (box.max.y() - p.y()) / size.y(), 0);
        }
        const float u = (p.x() - middle.x()) / size.x() + 0.5f, v = (box.max.y() - p.y()) / size.y(), w = (p.z() - middle.z()) / size.z() + 0.5f;
        const float grazing = 1 - std::abs(n.z());
        const float inward = views.side ? 0.f : 0.035f * grazing * grazing;
        Vec3 sum = Vec3::Zero();
        float weight = 0;
        const auto add = [&](const Vec3& c, float amount) { sum += c * amount, weight += amount; };
        const auto frontal = [](float x_) { return x_ > 0 ? x_ * x_ * x_ * x_ : 0.f; };
        float f, b;
        if (views.side || views.top) f = frontal(n.z()), b = frontal(-n.z());
        else f = ramp(-0.35f, 0.3f, n.z()), b = 1 - f;
        f *= visible(4, p), b *= visible(5, p);
        if (f > 0) add(look(views.front, u, v, inward), f);
        // Sin foto de atrás, el tono lo da la de lado: enseña el canto de esa espalda, y no la cara de delante.
        if (b > 0 && !views.back && views.side) add(look(*views.side, 1 - w, v, 0.02f), 0.75f * b), b *= 0.25f;
        if (b > 0) add(look(back, 1 - u, v, inward), b);
        if (views.side) {
            if (const float s = frontal(std::abs(n.x())) * visible(n.x() > 0 ? 0 : 1, p); s > 0) add(look(*views.side, 1 - w, v, 0), s);
        }
        if (views.top)
            if (const float t = frontal(n.y()) * visible(2, p); t > 0) add(look(*views.top, u, w, 0), t);
        // Donde no llega ninguna, los tonos de la foto que más cerca le queda.
        if (weight < 0.05f) {
            const float rest = 0.05f - weight;
            add(look(plain, u, v, 0.04f), views.side ? rest * 0.5f : rest);
            if (views.side) add(look(*views.side, 1 - w, v, 0.02f), rest * 0.5f);
        }
        return Vec3(sum / weight);
    };
    for (const size_t k : order) {
        const Chart& c = charts[k];
        const int cw = c.camera.width, ch = c.camera.height;
        std::vector<Vec3> color(c.seen.tri.size(), Vec3::Constant(0.5f));
        std::vector<uint8_t> covered(color.size(), 0);
        parallelFor(size_t(ch), 4, [&](size_t j) {
            for (int i = 0; i < cw; ++i) {
                const size_t at = j * size_t(cw) + size_t(i);
                const int32_t t = c.seen.tri[at];
                if (t < 0) continue;
                const Triangle& q = c.tris[size_t(t)];
                const float s1 = c.seen.weights[at].x(), s2 = c.seen.weights[at].y(), s0 = 1 - s1 - s2;
                const Vec3 p = mesh.positions()[size_t(q[0])] * s0 + mesh.positions()[size_t(q[1])] * s1 + mesh.positions()[size_t(q[2])] * s2;
                const Vec3 n = (normals[size_t(q[0])] * s0 + normals[size_t(q[1])] * s1 + normals[size_t(q[2])] * s2).normalized();
                color[at] = colorAt(p, n);
                covered[at] = 1;
            }
        });
        if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el cálculo");
        // Alrededor se extiende el color, para que no asome otro al difuminar.
        std::vector<float> ignored;
        std::vector<int32_t> which;
        nearestMarked(covered, cw, ch, ignored, &which);
        parallelFor(size_t(ch), 8, [&](size_t j) {
            for (int i = 0; i < cw; ++i) {
                const size_t at = j * size_t(cw) + size_t(i);
                const Vec3& from = color[which[at] >= 0 ? size_t(which[at]) : at];
                uint8_t* to = &atlas.rgba[4 * ((size_t(c.y) + j) * size_t(width) + size_t(c.x + i))];
                for (int e = 0; e < 3; ++e) to[e] = uint8_t(std::lround(std::clamp(from[e], 0.f, 1.f) * 255));
            }
        });
    }
    Material m;
    m.color = Vec3::Ones(), m.roughness = roughness;
    m.texture = textures::add(encodeJpg(atlas, 93), "las fotos del objeto");
    setMaterial(mesh, m, "all");
    std::vector<Vec2> corners(mesh.vertexCount());
    parallelFor(mesh.primCount(), 512, [&](size_t f) {
        const Chart& c = charts[size_t(chartOf[f])];
        size_t at = size_t(mesh.primStarts()[f]);
        for (const int32_t p : mesh.prim(f)) {
            const Vec2 q = c.camera.pixel(mesh.positions()[size_t(p)]);
            corners[at++] = Vec2((q.x() + 0.5f + float(c.x)) / float(atlas.width), 1 - (q.y() + 0.5f + float(c.y)) / float(atlas.height));
        }
    });
    setCornerUvs(mesh, corners);
}

}  // namespace ff::image3d
