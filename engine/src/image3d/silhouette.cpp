#include "image3d/silhouette.h"

#include "ai/vision.h"
#include "parallel.h"

#include <array>
#include <cmath>
#include <numeric>

namespace ff::image3d {

Vec3 toLab(const Vec3& display) {
    const Vec3 c = display.cwiseMax(0.f).array().pow(2.2f);
    const auto f = [](float t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.f / 116; };
    const float x = f((0.4124f * c.x() + 0.3576f * c.y() + 0.1805f * c.z()) / 0.9505f), y = f(0.2126f * c.x() + 0.7152f * c.y() + 0.0722f * c.z()),
                z = f((0.0193f * c.x() + 0.1192f * c.y() + 0.9505f * c.z()) / 1.089f);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}

void nearestMarked(const std::vector<uint8_t>& marked, int width, int height, std::vector<float>& squared, std::vector<int32_t>* which) {
    // Primero por columnas y luego, por filas, la envolvente de las parábolas (Felzenszwalb y Huttenlocher).
    const size_t w = size_t(width), h = size_t(height);
    constexpr float kFar = 1e12f;
    std::vector<int32_t> row(w * h, -1);
    parallelFor(w, 32, [&](size_t x) {
        int32_t last = -1;
        for (size_t y = 0; y < h; ++y) {
            if (marked[y * w + x]) last = int32_t(y);
            row[y * w + x] = last;
        }
        last = -1;
        for (size_t y = h; y-- > 0;) {
            if (marked[y * w + x]) last = int32_t(y);
            int32_t& r = row[y * w + x];
            if (last >= 0 && (r < 0 || last - int32_t(y) < int32_t(y) - r)) r = last;
        }
    });
    squared.assign(w * h, kFar);
    if (which) which->assign(w * h, -1);
    parallelFor(h, 8, [&](size_t y) {
        thread_local std::vector<int32_t> hull;
        thread_local std::vector<double> from;
        hull.clear(), from.clear();
        const auto up = [&](int32_t x) { const double d = double(row[y * w + size_t(x)]) - double(y); return d * d; };
        for (int32_t x = 0; x < width; ++x) {
            if (row[y * w + size_t(x)] < 0) continue;
            double start = -1e30;
            while (!hull.empty()) {
                const int32_t q = hull.back();
                start = (up(x) + double(x) * x - up(q) - double(q) * q) / (2.0 * (x - q));
                if (start > from.back()) break;
                hull.pop_back(), from.pop_back();
                start = -1e30;
            }
            hull.push_back(x), from.push_back(start);
        }
        if (hull.empty()) return;
        size_t k = 0;
        for (int32_t x = 0; x < width; ++x) {
            while (k + 1 < hull.size() && from[k + 1] < x) ++k;
            const double d = double(x - hull[k]);
            squared[y * w + size_t(x)] = float(d * d + up(hull[k]));
            if (which) (*which)[y * w + size_t(x)] = int32_t(size_t(row[y * w + size_t(hull[k])]) * w + size_t(hull[k]));
        }
    });
}

void soften(Plane& p, float sigma) {
    if (sigma <= 0) return;
    // Tres medias seguidas con pesos en los extremos, para que valga cualquier anchura.
    const float r = (std::sqrt(4 * sigma * sigma + 1) - 1) / 2;
    const int whole = int(r);
    const float part = r - float(whole), total = 2 * r + 1;
    const auto line = [&](float* first, size_t stride, int n) {
        thread_local std::vector<float> in;
        in.resize(size_t(n));
        for (int pass = 0; pass < 3; ++pass) {
            for (int i = 0; i < n; ++i) in[size_t(i)] = first[size_t(i) * stride];
            const auto get = [&](int i) { return in[size_t(std::clamp(i, 0, n - 1))]; };
            double sum = 0;
            for (int i = -whole; i <= whole; ++i) sum += double(get(i));
            for (int i = 0; i < n; ++i) {
                first[size_t(i) * stride] = float((sum + double(part) * double(get(i - whole - 1) + get(i + whole + 1))) / double(total));
                sum += double(get(i + whole + 1)) - double(get(i - whole));
            }
        }
    };
    parallelFor(size_t(p.height), 8, [&](size_t y) { line(p.v.data() + y * size_t(p.width), 1, p.width); });
    parallelFor(size_t(p.width), 8, [&](size_t x) { line(p.v.data() + x, size_t(p.width), p.height); });
}

Plane signedDistance(const std::vector<uint8_t>& inside, int width, int height, float smooth) {
    std::vector<uint8_t> outside(inside.size());
    for (size_t i = 0; i < inside.size(); ++i) outside[i] = !inside[i];
    std::vector<float> toOut, toIn;
    nearestMarked(outside, width, height, toOut);
    nearestMarked(inside, width, height, toIn);
    Plane d(width, height);
    for (size_t i = 0; i < inside.size(); ++i) d.v[i] = inside[i] ? std::sqrt(toOut[i]) - 0.5f : 0.5f - std::sqrt(toIn[i]);
    soften(d, smooth);
    return d;
}

std::vector<int32_t> islands(const std::vector<uint8_t>& mask, int width, int height, std::vector<int32_t>& sizes) {
    std::vector<int32_t> label(mask.size(), -1), stack;
    sizes.clear();
    for (size_t s = 0; s < mask.size(); ++s) {
        if (!mask[s] || label[s] >= 0) continue;
        const auto id = int32_t(sizes.size());
        sizes.push_back(0);
        stack.assign(1, int32_t(s));
        label[s] = id;
        while (!stack.empty()) {
            const int32_t p = stack.back();
            stack.pop_back();
            ++sizes.back();
            const int x = p % width, y = p / width;
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= width || ny >= height) continue;
                const int32_t q = ny * width + nx;
                if (mask[size_t(q)] && label[size_t(q)] < 0) label[size_t(q)] = id, stack.push_back(q);
            }
        }
    }
    return label;
}

Vec3 Cutout::sample(float u, float v) const {
    const float x = std::clamp(u * objectWidth() + kMargin - 0.5f, 0.f, float(width - 1)), y = std::clamp(v * objectHeight() + kMargin - 0.5f, 0.f, float(height - 1));
    const int i = std::min(int(x), width - 2), j = std::min(int(y), height - 2);
    const float a = x - float(i), b = y - float(j);
    const Vec3* p = color.data() + size_t(j) * size_t(width) + size_t(i);
    const Vec3 upper = p[0] * (1 - a) + p[1] * a, lower = p[width] * (1 - a) + p[width + 1] * a;
    return upper * (1 - b) + lower * b;
}

Cutout Cutout::mirrored() const {
    Cutout m = *this;
    for (int y = 0; y < height; ++y) {
        const auto from = size_t(y) * size_t(width);
        std::reverse(m.inside.begin() + int64_t(from), m.inside.begin() + int64_t(from) + width);
        std::reverse(m.color.begin() + int64_t(from), m.color.begin() + int64_t(from) + width);
        std::reverse(m.distance.v.begin() + int64_t(from), m.distance.v.begin() + int64_t(from) + width);
    }
    return m;
}

namespace {

/// Las fotos muy grandes se reducen haciendo medias: no aportan más y ocupan mucha memoria.
Picture sensible(const Picture& in) {
    constexpr int kMost = 1600;
    const int most = std::max(in.width, in.height);
    if (most <= kMost) return in;
    Picture out(std::max(1, int(int64_t(in.width) * kMost / most)), std::max(1, int(int64_t(in.height) * kMost / most)));
    parallelFor(size_t(out.height), 8, [&](size_t row) {
        const int y0 = int(int64_t(row) * in.height / out.height), y1 = std::max(y0 + 1, int((int64_t(row) + 1) * in.height / out.height));
        for (int x = 0; x < out.width; ++x) {
            const int x0 = int(int64_t(x) * in.width / out.width), x1 = std::max(x0 + 1, int((int64_t(x) + 1) * in.width / out.width));
            Vec4 sum = Vec4::Zero();
            for (int j = y0; j < y1; ++j)
                for (int i = x0; i < x1; ++i) sum += in.at(i, j);
            out.at(x, int(row)) = sum / float((y1 - y0) * (x1 - x0));
        }
    });
    return out;
}

/// Diferencia de cada punto con el fondo si el fondo es liso o un degradado suave; vacío si no lo es.
/// La claridad cuenta menos que el tono, para no tomar por objeto las sombras suaves.
std::vector<float> fromPlainBackground(const Picture& p, float& threshold) {
    const int ring = std::max(2, std::min(p.width, p.height) / 50);
    std::vector<Vec3> lab(p.color.size());
    parallelFor(lab.size(), 4096, [&](size_t i) { lab[i] = toLab(ai::seen(p.color[i])).cwiseProduct(Vec3(0.6f, 1.2f, 1.2f)); });
    std::vector<std::pair<int, int>> places;
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x)
            if (x < ring || y < ring || x >= p.width - ring || y >= p.height - ring) places.emplace_back(x, y);
    // Un plano por canal que pase por el borde de la foto, quitando en cada vuelta lo que se aleja.
    Eigen::Matrix3d plane = Eigen::Matrix3d::Zero();
    const auto coordinates = [&](int x, int y) { return Vec3d(1, double(x) / p.width - 0.5, double(y) / p.height - 0.5); };
    const auto error = [&](int x, int y) {
        const Vec3 expected = (plane.transpose() * coordinates(x, y)).cast<float>();
        return (lab[p.index(x, y)] - expected).norm();
    };
    std::vector<float> errors(places.size(), 0.f);
    float limit = 1;
    for (int pass = 0; pass < 6; ++pass) {
        Eigen::Matrix3d a = Eigen::Matrix3d::Identity() * 1e-9, b = Eigen::Matrix3d::Zero();
        for (size_t i = 0; i < places.size(); ++i) {
            if (errors[i] > limit) continue;
            const Vec3d c = coordinates(places[i].first, places[i].second);
            a += c * c.transpose();
            b += c * lab[p.index(places[i].first, places[i].second)].cast<double>().transpose();
        }
        plane = a.inverse() * b;
        for (size_t i = 0; i < places.size(); ++i) errors[i] = error(places[i].first, places[i].second);
        std::vector<float> sorted = errors;
        std::nth_element(sorted.begin(), sorted.begin() + int64_t(sorted.size() / 2), sorted.end());
        limit = std::max(2.5f, 2.5f * sorted[sorted.size() / 2]);
    }
    const auto close = std::count_if(errors.begin(), errors.end(), [&](float e) { return e <= limit; });
    if (limit > 9 || double(close) < 0.8 * double(errors.size())) return {};
    threshold = std::max(6.f, limit * 1.6f);
    std::vector<float> out(p.color.size());
    parallelFor(size_t(p.height), 8, [&](size_t y) {
        for (int x = 0; x < p.width; ++x) out[p.index(x, int(y))] = error(x, int(y));
    });
    return out;
}

/// Lo que se alcanza desde el borde de la foto sin salir de `open`.
std::vector<uint8_t> reachable(const std::vector<uint8_t>& open, int width, int height) {
    std::vector<uint8_t> seen(open.size(), 0);
    std::vector<int32_t> stack;
    const auto visit = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= width || y >= height) return;
        const auto i = size_t(y) * size_t(width) + size_t(x);
        if (open[i] && !seen[i]) seen[i] = 1, stack.push_back(int32_t(i));
    };
    for (int x = 0; x < width; ++x) visit(x, 0), visit(x, height - 1);
    for (int y = 0; y < height; ++y) visit(0, y), visit(width - 1, y);
    while (!stack.empty()) {
        const int x = stack.back() % width, y = stack.back() / width;
        stack.pop_back();
        visit(x + 1, y), visit(x - 1, y), visit(x, y + 1), visit(x, y - 1);
    }
    return seen;
}

}  // namespace

Cutout cutOut(const Picture& given, Cut cut, const std::string& what, std::stop_token stop, const std::function<void(std::string)>& warn) {
    if (given.width < 8 || given.height < 8) throw std::runtime_error(what + " es demasiado pequeña: hacen falta al menos 8 puntos por lado");
    const Picture p = sensible(given);
    const size_t n = p.color.size();
    std::vector<uint8_t> inside(n, 0);
    const auto clear = std::count_if(p.color.begin(), p.color.end(), [](const Vec4& c) { return c.w() < 0.5f; });
    const bool transparent = double(clear) > 0.002 * double(n);
    if (cut == Cut::Ready && !transparent) throw std::runtime_error(what + " no tiene transparencia. Elige «Quitar el fondo: automático» para que el programa la recorte");
    float threshold = 0;
    std::vector<float> difference;
    if (cut == Cut::Auto && !transparent) difference = fromPlainBackground(p, threshold);
    if (transparent && cut != Cut::Ai) {
        for (size_t i = 0; i < n; ++i) inside[i] = p.color[i].w() >= 0.5f;
    } else if (!difference.empty()) {
        std::vector<uint8_t> open(n);
        for (size_t i = 0; i < n; ++i) open[i] = difference[i] < threshold;
        const auto outside = reachable(open, p.width, p.height);
        for (size_t i = 0; i < n; ++i) inside[i] = !outside[i];
        // Lo que se ve a través de un asa también es fondo. Se pide que se parezca más, para
        // no agujerear una etiqueta blanca sobre fondo blanco.
        std::vector<uint8_t> enclosed(n);
        for (size_t i = 0; i < n; ++i) enclosed[i] = inside[i] && open[i];
        std::vector<int32_t> sizes;
        const auto label = islands(enclosed, p.width, p.height, sizes);
        std::vector<double> sum(sizes.size(), 0);
        for (size_t i = 0; i < n; ++i)
            if (label[i] >= 0) sum[size_t(label[i])] += double(difference[i]);
        const auto area = std::count(inside.begin(), inside.end(), uint8_t(1));
        for (size_t i = 0; i < n; ++i)
            if (const int32_t l = label[i]; l >= 0 && sizes[size_t(l)] > std::max(24.0, 0.0015 * double(area)) && sum[size_t(l)] < 0.45 * double(threshold) * sizes[size_t(l)]) inside[i] = 0;
        // La sombra en el suelo, que al sol es azulada, y la luz de color que rebota en él. Con el color solo no
        // se distinguen de un objeto oscuro: si hay algo que pueda serlo, decide la IA.
        std::vector<uint8_t> shade(n, 0);
        Vec3 paper = Vec3::Zero();
        double papers = 0;
        for (size_t i = 0; i < n; ++i)
            if (outside[i]) paper += toLab(ai::seen(p.color[i])), ++papers;
        if (papers > 0) paper /= float(papers);
        parallelFor(n, 4096, [&](size_t i) {
            if (!inside[i]) return;
            const Vec3 c = toLab(ai::seen(p.color[i]));
            const float tone = std::hypot(c.y() - paper.y(), c.z() - paper.z());
            shade[i] = c.x() > 0.04f * paper.x() && (c.x() < paper.x() ? tone < 32 : tone < 14);
        });
        // Lo blanco sobre blanco tampoco se distingue por el color: donde el objeto se confunde con el
        // fondo, el contorno se apoya en la IA. Se nota en que el fondo se le mete dentro.
        const bool pale = [&] {
            size_t near_ = 0, edge = 0;
            for (int y = 1; y + 1 < p.height; ++y)
                for (int x = 1; x + 1 < p.width; ++x) {
                    const size_t i = p.index(x, y);
                    if (!inside[i] || (inside[i - 1] && inside[i + 1] && inside[i - size_t(p.width)] && inside[i + size_t(p.width)])) continue;
                    ++edge;
                    // Un contorno claro pasa de golpe del fondo al objeto; el que se deshace, poco a poco.
                    float most = 0;
                    for (int dy = -3; dy <= 3; ++dy)
                        for (int dx = -3; dx <= 3; ++dx)
                            if (const int u = x + dx, v = y + dy; u >= 0 && v >= 0 && u < p.width && v < p.height) most = std::max(most, difference[p.index(u, v)]);
                    near_ += most < 2.5f * threshold;
                }
            return double(near_) > 0.04 * double(edge);
        }();
        const bool shaded = double(std::count(shade.begin(), shade.end(), uint8_t(1))) > 0.02 * double(area);
        if (shaded || pale) {
            float confidence = 0;
            const auto seen = ai::objectMask(p, true, stop, &confidence);
            if (pale && confidence > 0.8f) {
                size_t both = 0, added = 0;
                for (size_t i = 0; i < n; ++i) both += inside[i] && seen[i] > 0.5f, added += outside[i] && seen[i] > 0.5f;
                // Solo si está hablando del mismo objeto.
                if (double(both) > 0.6 * double(area) && double(added) < 0.8 * double(area))
                    for (size_t i = 0; i < n; ++i) inside[i] = inside[i] || (outside[i] && seen[i] > 0.5f);
            }
            size_t agreed = 0;
            std::vector<uint8_t> doubtful(n);
            for (size_t i = 0; i < n; ++i) agreed += inside[i] && seen[i] > 0.6f, doubtful[i] = shade[i] && seen[i] < 0.35f;
            if (shaded && confidence > 0.8f && double(agreed) > 0.25 * double(area)) {
                // Lo fino se deja: puede ser una pata que la IA no ha visto. Una sombra tiene cuerpo.
                const Plane depth = signedDistance(doubtful, p.width, p.height, 0);
                const auto where = islands(doubtful, p.width, p.height, sizes);
                std::vector<float> thick(sizes.size(), 0);
                for (size_t i = 0; i < n; ++i)
                    if (where[i] >= 0) thick[size_t(where[i])] = std::max(thick[size_t(where[i])], depth.v[i]);
                const float least = std::max(3.f, 0.012f * std::sqrt(float(area)));
                for (size_t i = 0; i < n; ++i)
                    if (where[i] >= 0 && thick[size_t(where[i])] > least) inside[i] = 0;
            }
        }
    } else {
        float confidence = 1;
        const auto mask = ai::objectMask(p, true, stop, &confidence);
        if (confidence < 0.3f) throw std::runtime_error(what + " no muestra ningún objeto que la IA distinga. Prueba con uno solo, entero y sobre un fondo liso");
        for (size_t i = 0; i < n; ++i) inside[i] = mask[i] >= 0.5f;
    }
    // Fuera las motas: se queda lo grande.
    std::vector<int32_t> sizes;
    const auto label = islands(inside, p.width, p.height, sizes);
    const int32_t largest = sizes.empty() ? 0 : *std::max_element(sizes.begin(), sizes.end());
    if (largest < 48 || double(largest) < 0.0008 * double(n)) throw std::runtime_error(what + " está vacía: no se distingue ningún objeto del fondo");
    int x0 = p.width, y0 = p.height, x1 = 0, y1 = 0;
    size_t kept = 0;
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            const size_t i = p.index(x, y);
            inside[i] = inside[i] && double(sizes[size_t(label[i])]) > 0.02 * largest;
            if (!inside[i]) continue;
            ++kept, x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
        }
    if (double(kept) > 0.985 * double(n)) throw std::runtime_error(what + " no deja ver el fondo: el objeto tiene que salir entero, con un poco de sitio alrededor");
    if ((x0 == 0) + (y0 == 0) + (x1 == p.width) + (y1 == p.height) > 1 && !transparent)
        warn(what + " parece cortar el objeto por el borde: para que salga entero, deja sitio alrededor");
    constexpr int m = Cutout::kMargin;
    Cutout out;
    out.width = x1 - x0 + 2 * m, out.height = y1 - y0 + 2 * m;
    out.inside.assign(size_t(out.width) * size_t(out.height), 0);
    out.color.assign(out.inside.size(), Vec3::Zero());
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const size_t to = size_t(y - y0 + m) * size_t(out.width) + size_t(x - x0 + m), from = p.index(x, y);
            out.inside[to] = inside[from];
            if (inside[from]) out.color[to] = ai::seen(p.color[from]);
        }
    out.distance = signedDistance(out.inside, out.width, out.height);
    // En el borde, el color está mezclado con el del fondo: se toma el de un poco más adentro.
    std::vector<uint8_t> pure(out.inside.size(), 0);
    for (int y = 1; y + 1 < out.height; ++y)
        for (int x = 1; x + 1 < out.width; ++x) {
            const size_t i = out.distance.index(x, y);
            if (!out.inside[i]) continue;
            bool ridge = true;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) ridge = ridge && out.distance.at(x + dx, y + dy) <= out.distance.v[i];
            pure[i] = ridge || out.distance.v[i] >= 2.2f;
        }
    std::vector<float> ignored;
    std::vector<int32_t> which;
    nearestMarked(pure, out.width, out.height, ignored, &which);
    const std::vector<Vec3> now = out.color;
    for (size_t i = 0; i < now.size(); ++i)
        if (which[i] >= 0) out.color[i] = now[size_t(which[i])];
    return out;
}

}  // namespace ff::image3d
