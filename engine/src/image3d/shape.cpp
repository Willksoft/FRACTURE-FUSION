// Cómo se saca el volumen. La silueta de frente dice el ancho y el alto; el fondo sale de
// «hincharla»: se resuelve ∇²u = -2 dentro de ella con u = 0 en el contorno, y la mitad del
// fondo es √u. En una tira de ancho 2R eso da un cilindro exacto, y donde un asa se une al
// cuerpo, una unión suave. Los finales rectos (la base de un vaso) se dejan libres para que
// no se redondeen. Si hay foto de lado, cada altura se estira hasta el fondo que se ve en ella.
#include "image3d/shape.h"

#include "ai/vision.h"
#include "ff/mesh_ops.h"
#include "parallel.h"

#include <array>
#include <cmath>
#include <numeric>

namespace ff::image3d {
namespace {

void check(const std::stop_token& stop) {
    if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el cálculo");
}

/// Silueta en metros: positiva dentro, distancia al contorno. La fila 0 está arriba.
struct Outline {
    Plane d;
    float left = 0, top = 0, step = 1;  ///< Lugar del centro del primer punto.

    float at(float a, float b) const { return d.sample((a - left) / step, (top - b) / step); }
    float a(int x) const { return left + float(x) * step; }
    float b(int y) const { return top - float(y) * step; }
};

/// Lleva un recorte a metros. La caja del objeto queda centrada en `middle`, apoyada en `bottom`.
Outline outline(const Cutout& c, float wide, float tall, float step, float middle, float bottom) {
    constexpr int pad = 4;
    Outline o;
    o.step = step;
    o.d = Plane(int(std::ceil(wide / step)) + 2 * pad + 1, int(std::ceil(tall / step)) + 2 * pad + 1);
    o.left = middle - float(o.d.width - 1) * step / 2;
    o.top = bottom + tall + float(pad) * step;
    const float sx = wide / c.objectWidth(), sy = tall / c.objectHeight();
    // Al reducir, primero se hace la media: así no se cuelan dientes de sierra.
    Plane source = c.distance;
    if (const float shrink = step / std::max(sx, sy); shrink > 1.2f) soften(source, 0.4f * shrink);
    parallelFor(size_t(o.d.height), 8, [&](size_t y) {
        for (int x = 0; x < o.d.width; ++x) {
            const float px = (o.a(x) - middle) / sx + c.objectWidth() / 2 + Cutout::kMargin - 0.5f, py = (bottom + tall - o.b(int(y))) / sy + Cutout::kMargin - 0.5f;
            // Fuera del recorte la distancia sigue creciendo.
            const float ox = std::max({0.f, -px, px - float(c.width - 1)}), oy = std::max({0.f, -py, py - float(c.height - 1)});
            o.d.at(x, int(y)) = (source.sample(px, py) - std::hypot(ox, oy)) * std::min(sx, sy);
        }
    });
    return o;
}

/// Tramos de dentro en una fila, en metros.
struct Span {
    float from, to;
    float middle() const { return (from + to) / 2; }
    float half() const { return (to - from) / 2; }
};
std::vector<Span> spans(const Outline& o, int y) {
    std::vector<Span> out;
    bool in = false;
    for (int x = 1; x < o.d.width; ++x) {
        const float p = o.d.at(x - 1, y), q = o.d.at(x, y);
        if ((p > 0) == (q > 0)) continue;
        const float edge = o.a(x - 1) + o.step * p / (p - q);
        if (!in) out.push_back({edge, edge});
        else out.back().to = edge;
        in = !in;
    }
    if (in) out.pop_back();
    std::erase_if(out, [&](const Span& s) { return s.to - s.from < 0.5f * o.step; });
    return out;
}

/// Cuánto coincide una silueta con otra. Las dos con la misma rejilla.
double overlap(const Plane& a, const Plane& b) {
    size_t both = 0, any = 0;
    for (size_t i = 0; i < a.v.size(); ++i) both += a.v[i] > 0 && b.v[i] > 0, any += a.v[i] > 0 || b.v[i] > 0;
    return any ? double(both) / double(any) : 0;
}

/// La silueta y su reflejo, si se parecen; el eje se busca cerca del centro.
double mirrorOf(const Outline& o, float& axis) {
    double best = -1;
    const float reach = 0.06f * float(o.d.width) * o.step;
    Plane other = o.d;
    for (int k = -12; k <= 12; ++k) {
        const float middle = o.left + float(o.d.width - 1) * o.step / 2 + reach * float(k) / 12;
        for (int y = 0; y < o.d.height; ++y)
            for (int x = 0; x < o.d.width; ++x) other.at(x, y) = o.at(2 * middle - o.a(x), o.b(y));
        if (const double s = overlap(o.d, other) - 1e-6 * std::abs(k); s > best) best = s, axis = middle;
    }
    return best;
}

/// Finales rectos de la forma: fila o columna del contorno que queda libre en cada dirección.
/// `open[k]` marca los puntos de dentro cuyo vecino en la dirección k está fuera y no cuenta.
constexpr std::array<std::pair<int, int>, 4> kWays{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};

std::array<std::vector<uint8_t>, 4> flatEnds(const Plane& d) {
    std::array<std::vector<uint8_t>, 4> open;
    for (auto& o : open) o.assign(d.v.size(), 0);
    const auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < d.width && y < d.height && d.at(x, y) > 0; };
    for (size_t k = 0; k < 4; ++k) {
        const auto [dx, dy] = kWays[k];
        const bool vertical = dy != 0;
        const int across = vertical ? d.width : d.height, along = vertical ? d.height : d.width;
        const auto point = [&](int i, int j) { return vertical ? std::pair{i, j} : std::pair{j, i}; };
        const int way = vertical ? dy : dx;
        const auto edge = [&](int i, int j) {
            const auto [x, y] = point(i, j);
            return i >= 0 && i < across && j >= 0 && j < along && in(x, y) && !in(x + dx, y + dy);
        };
        /// Contorno de la columna siguiente cerca de este, o -1.
        const auto next = [&](int i, int j, int reach) {
            for (int r = 0; r <= reach; ++r)
                for (const int s : {j + r * way, j - r * way})
                    if (edge(i, s)) return s;
            return -1;
        };
        std::vector<uint8_t> done(d.v.size(), 0), slope(d.v.size(), 0);
        for (int i0 = 0; i0 < across; ++i0)
            for (int j0 = 0; j0 < along; ++j0) {
                const auto [sx, sy] = point(i0, j0);
                if (!edge(i0, j0) || done[d.index(sx, sy)]) continue;
                std::vector<int> run{j0};
                for (int i = i0 + 1;; ++i) {
                    const int j = next(i, run.back(), 1);
                    if (j < 0) break;
                    // Se acaba donde la pendiente pasa de un tercio.
                    const int back = std::min<int>(int(run.size()), 8);
                    if (const int rise = std::abs(j - run[run.size() - size_t(back)]); back >= 6 && rise * 3 > back) {
                        if (rise < 2 * back)
                            if (const auto [x, y] = point(i, j); in(x, y)) slope[d.index(x, y)] = 1;
                        break;
                    }
                    run.push_back(j);
                }
                const int length = int(run.size());
                for (int q = 0; q < length; ++q) {
                    const auto [x, y] = point(i0 + q, run[size_t(q)]);
                    done[d.index(x, y)] = 1;
                }
                if (length < 4) continue;
                // Los trocitos de una cuesta (el pico de una jarra) no son finales, aunque cada uno lo parezca.
                if (slope[d.index(sx, sy)] && length < across / 10) continue;
                if (std::abs(run.back() - run.front()) * 5 > 2 * length) continue;  // ni los de una curva a 45 grados
                // Los dos extremos tienen que ser esquinas: en un círculo la curva dobla poco a poco.
                const int corner = std::max(3, int(0.13f * float(length)));
                const auto turns = [&](int i, int j, int side) {
                    for (int q = 1; q <= corner; ++q) {
                        // Un costado recto entre dos salientes (el cuerpo de una taza junto a su asa) no es un final.
                        if (const auto [x, y] = point(i + side * q, j + 2 * way); !vertical && in(x, y)) return false;
                        const int n = next(i + side * q, j, 1 + q / 2);
                        if (n < 0) return true;
                        if (std::abs(n - j) > std::max(2, int(0.8f * float(q)))) return true;
                    }
                    return false;
                };
                if (!turns(i0, run.front(), -1) || !turns(i0 + length - 1, run.back(), 1)) continue;
                std::vector<int> depth;
                for (int q = 0; q < length; ++q) {
                    int n = 0;
                    for (int j = run[size_t(q)];; j -= way, ++n)
                        if (const auto [x, y] = point(i0 + q, j); !in(x, y)) break;
                    depth.push_back(n);
                }
                std::nth_element(depth.begin(), depth.begin() + length / 2, depth.end());
                // Una losa ancha y baja no acaba por arriba ni por abajo, sino por los lados.
                if (float(depth[size_t(length) / 2]) < (vertical ? 0.55f : 1.4f) * float(length)) continue;
                for (int q = 0; q < length; ++q) {
                    const auto [x, y] = point(i0 + q, run[size_t(q)]);
                    open[k][d.index(x, y)] = 1;
                    // En una cuesta, el canto de cada escalón de la rejilla tampoco es contorno.
                    for (const int side : {1, -1}) {
                        if (q + side < 0 || q + side >= length) continue;
                        const size_t toward = vertical ? (side > 0 ? 0 : 1) : (side > 0 ? 2 : 3);
                        for (int j = run[size_t(q)]; (j - run[size_t(q + side)]) * way > 0; j -= way) {
                            const auto [sx2, sy2] = point(i0 + q, j);
                            open[toward][d.index(sx2, sy2)] = 1;
                        }
                    }
                }
            }
    }
    return open;
}

/// Media anchura al cuadrado de cada sitio (`u`) y la que tiene su parte en el centro (`middle`).
struct Puffed {
    Plane flat;  ///< 1 junto a un final recto, 0 lejos; vacío si no hay ninguno.
    Outline outline;
    Plane u, middle;
};

Puffed puffed(const Outline& o, const std::stop_token& stop) {
    const int w = o.d.width, h = o.d.height;
    const auto open = flatEnds(o.d);
    Puffed out{{}, o, Plane(w, h), Plane(w, h)};
    std::vector<int32_t> cells;
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x)
            if (o.d.at(x, y) > 0) cells.push_back(int32_t(o.d.index(x, y)));
    const float hh = o.step * o.step;
    // Radio de cada sitio sin contar los finales rectos.
    std::vector<uint8_t> edge(o.d.v.size(), 0);
    for (const int32_t c : cells)
        for (size_t k = 0; k < 4; ++k) {
            const auto next = size_t(c + kWays[k].first + kWays[k].second * w);
            if (o.d.v[next] <= 0 && !open[k][size_t(c)]) edge[next] = 1;
        }
    std::vector<float> radius;
    nearestMarked(edge, w, h, radius);
    // Cada punto es la media de sus vecinos más un poco. Fuera, el valor que hace que el cero
    // caiga justo en el contorno, aunque pase entre dos puntos.
    struct Cell {
        int32_t at;
        std::array<int32_t, 4> next;  ///< -1 si no cuenta.
        float inverse;
    };
    std::array<std::vector<Cell>, 2> colors;
    double mean = 0;
    for (const int32_t c : cells) {
        Cell cell{c, {-1, -1, -1, -1}, 0};
        float sum = 0;
        for (size_t k = 0; k < 4; ++k) {
            const int32_t n = c + kWays[k].first + kWays[k].second * w;
            if (o.d.v[size_t(n)] > 0) cell.next[k] = n, sum += 1;
            else if (!open[k][size_t(c)]) sum += 1 + std::min(-o.d.v[size_t(n)] / std::max(o.d.v[size_t(c)], 1e-9f), 4.f);
        }
        cell.inverse = 1 / std::max(sum, 1e-3f);
        out.u.v[size_t(c)] = std::max(radius[size_t(c)], 0.25f) < 1e11f ? radius[size_t(c)] * hh * 0.5f : hh;
        mean = std::max(mean, double(std::min(radius[size_t(c)], 1e8f)));
        colors[size_t((c % w + c / w) & 1)].push_back(cell);
    }
    // Relajación roja y negra: cada color depende solo del otro, así que da igual cuántos hilos haya.
    const double wide = std::max(4.0, 2.2 * std::sqrt(mean));
    const auto omega = float(2 / (1 + std::sin(kPi / wide)));
    const int rounds = std::clamp(int(3.2 * wide), 40, 1400);
    for (int round = 0; round < rounds; ++round) {
        if (round % 32 == 0) check(stop);
        for (const auto& list : colors)
            tbb::parallel_for(tbb::blocked_range<size_t>(0, list.size(), 8192), [&](const tbb::blocked_range<size_t>& range) {
                for (size_t i = range.begin(); i != range.end(); ++i) {
                    const Cell& c = list[i];
                    float sum = 2 * hh;
                    for (const int32_t n : c.next)
                        if (n >= 0) sum += out.u.v[size_t(n)];
                    float& u = out.u.v[size_t(c.at)];
                    u += omega * (sum * c.inverse - u);
                }
            });
    }
    for (const int32_t c : cells) out.u.v[size_t(c)] = std::max(out.u.v[size_t(c)], 1e-6f * hh);
    // Desde cada punto se sube por la pendiente hasta el centro de su parte.
    std::vector<int32_t> order = cells;
    std::sort(order.begin(), order.end(), [&](int32_t a, int32_t b) { return out.u.v[size_t(a)] != out.u.v[size_t(b)] ? out.u.v[size_t(a)] > out.u.v[size_t(b)] : a < b; });
    Plane wanted(w, h), weight(w, h);
    for (const int32_t c : order) {
        const float u = out.u.v[size_t(c)];
        int32_t best = -1;
        float steepest = 0.35f * std::sqrt(u) * o.step;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int32_t n = c + dx + dy * w;
                if (n == c || o.d.v[size_t(n)] <= 0) continue;
                const float rise = (out.u.v[size_t(n)] - u) / (dx && dy ? 1.41421f : 1.f);
                if (rise > steepest) steepest = rise, best = n;
            }
        out.middle.v[size_t(c)] = best >= 0 ? out.middle.v[size_t(best)] : u;
        wanted.v[size_t(c)] = best >= 0 ? wanted.v[size_t(best)] : std::max(std::pow(std::max(std::sqrt(radius[size_t(c)]) - 0.5f, 0.f), 2.f) * hh, u);
        weight.v[size_t(c)] = 1;
    }
    const float blur = 0.02f * float(std::max(w, h));
    for (Plane* p : {&out.middle, &wanted, &weight}) soften(*p, blur);
    // Un disco se queda corto con esta cuenta (es una bola, no una tira): se lleva a su radio.
    for (const int32_t c : cells) {
        const float m = out.middle.v[size_t(c)] / weight.v[size_t(c)], r = wanted.v[size_t(c)] / weight.v[size_t(c)];
        const float grow = std::clamp(r / std::max(m, 1e-12f), 1.f, 2.2f);
        out.u.v[size_t(c)] *= grow;
        out.middle.v[size_t(c)] = std::max(m * grow, out.u.v[size_t(c)]);
    }
    // Fuera sigue bajando, para que la superficie llegue al contorno sin escalones.
    std::vector<uint8_t> inside(o.d.v.size());
    for (size_t i = 0; i < inside.size(); ++i) inside[i] = o.d.v[i] > 0;
    std::vector<float> ignored;
    std::vector<int32_t> which;
    nearestMarked(inside, w, h, ignored, &which);
    for (size_t i = 0; i < inside.size(); ++i) {
        if (inside[i] || which[i] < 0) continue;
        const auto n = size_t(which[i]);
        out.middle.v[i] = out.middle.v[n];
        // En un final recto sigue igual: ahí corta la silueta, y bajar dejaría un diente en cada escalón de una cuesta.
        const bool flat = std::any_of(open.begin(), open.end(), [&](const auto& list) { return list[n] != 0; });
        out.u.v[i] = flat ? out.u.v[n] : 2 * std::sqrt(out.middle.v[n]) * std::min(o.d.v[i], 0.f);
    }
    std::vector<uint8_t> ends(o.d.v.size(), 0);
    for (const auto& list : open)
        for (size_t i = 0; i < ends.size(); ++i) ends[i] |= list[i];
    if (std::any_of(ends.begin(), ends.end(), [](uint8_t e) { return e != 0; })) {
        nearestMarked(ends, w, h, ignored);
        out.flat = Plane(w, h);
        for (size_t i = 0; i < ends.size(); ++i) out.flat.v[i] = std::clamp(2 - std::sqrt(ignored[i]) / 5, 0.f, 1.f);
    }
    return out;
}

/// Cuánto cambia de una fila a otra el tramo de un lado: un asa o unas patas dan saltos.
double jumps(const Outline& o) {
    double sum = 0, widest = 1e-9;
    std::vector<Span> last;
    for (int y = 0; y < o.d.height; ++y) {
        const auto now = spans(o, y);
        for (const Span& s : now) widest = std::max(widest, double(s.half()));
        if (!now.empty() && !last.empty())
            sum += std::abs(double(now.front().from - last.front().from)) + std::abs(double(now.back().to - last.back().to)) + 0.5 * widest * std::abs(double(now.size()) - double(last.size()));
        last = now;
    }
    return sum / widest;
}

/// Reglas por altura que da la vista que no hincha: dónde está el centro y cuánto fondo hay.
struct Row {
    std::vector<Span> depth;
    float peak = 0;  ///< Lo más hinchado de esa fila, sin estirar.
};

/// Malla de la superficie donde el campo cruza el cero. Un punto por cubo atravesado
/// («redes de superficie»), así que queda cerrada y sin escalones.
Geometry surface(const std::vector<float>& f, const std::array<int, 3>& n, const Vec3& origin, float h) {
    const auto index = [&](int i, int j, int k) { return size_t(i) + size_t(n[0]) * (size_t(j) + size_t(n[1]) * size_t(k)); };
    const size_t layer = size_t(n[0]) * size_t(n[1]);
    std::vector<std::vector<std::pair<int32_t, Vec3>>> found(size_t(n[2] - 1));
    parallelFor(found.size(), 1, [&](size_t k) {
        for (int j = 0; j + 1 < n[1]; ++j)
            for (int i = 0; i + 1 < n[0]; ++i) {
                float v[8];
                int mask = 0;
                for (int c = 0; c < 8; ++c) {
                    v[c] = f[index(i + (c & 1), j + ((c >> 1) & 1), int(k) + (c >> 2))];
                    mask |= (v[c] > 0) << c;
                }
                if (mask == 0 || mask == 255) continue;
                Vec3 sum = Vec3::Zero();
                int count = 0;
                for (int c = 0; c < 8; ++c)
                    for (int a = 0; a < 3; ++a) {
                        const int e = c | (1 << a);
                        if (e == c || (v[c] > 0) == (v[e] > 0)) continue;
                        Vec3 p(float(c & 1), float((c >> 1) & 1), float(c >> 2));
                        p[a] = v[c] / (v[c] - v[e]);
                        sum += p, ++count;
                    }
                found[k].emplace_back(int32_t(size_t(j) * size_t(n[0]) + size_t(i)), origin + h * (Vec3(float(i), float(j), float(k)) + sum / float(count)));
            }
    });
    std::vector<int32_t> first{0};
    std::vector<Vec3> points;
    for (const auto& list : found) {
        for (const auto& [at, p] : list) points.push_back(p);
        first.push_back(int32_t(points.size()));
    }
    std::vector<std::vector<int32_t>> faces(found.size());
    parallelFor(found.size(), 1, [&](size_t k) {
        // Número del punto de cada cubo de esta capa y de la anterior.
        thread_local std::vector<int32_t> now, before;
        now.assign(layer, -1), before.assign(layer, -1);
        for (size_t i = 0; i < found[k].size(); ++i) now[size_t(found[k][i].first)] = first[k] + int32_t(i);
        if (k > 0)
            for (size_t i = 0; i < found[k - 1].size(); ++i) before[size_t(found[k - 1][i].first)] = first[k - 1] + int32_t(i);
        const auto quad = [&](int32_t a, int32_t b, int32_t c, int32_t d, bool flip) {
            if (flip) faces[k].insert(faces[k].end(), {d, c, b, a});
            else faces[k].insert(faces[k].end(), {a, b, c, d});
        };
        for (const auto& [at, p] : found[k]) {
            const int i = at % n[0], j = at / n[0];
            const float v = f[index(i, j, int(k))];
            const auto cell = [&](const std::vector<int32_t>& from, int x, int y) { return from[size_t(y) * size_t(n[0]) + size_t(x)]; };
            // Las tres aristas que salen de la esquina inferior, con los cuatro cubos que las rodean.
            if (j > 0 && k > 0 && (v > 0) != (f[index(i + 1, j, int(k))] > 0)) quad(cell(before, i, j - 1), cell(before, i, j), cell(now, i, j), cell(now, i, j - 1), v <= 0);
            if (i > 0 && k > 0 && (v > 0) != (f[index(i, j + 1, int(k))] > 0)) quad(cell(before, i - 1, j), cell(now, i - 1, j), cell(now, i, j), cell(before, i, j), v <= 0);
            if (i > 0 && j > 0 && (v > 0) != (f[index(i, j, int(k) + 1)] > 0)) quad(cell(now, i - 1, j - 1), cell(now, i, j - 1), cell(now, i, j), cell(now, i - 1, j), v <= 0);
        }
    });
    std::vector<int32_t> vertices, starts{0};
    for (const auto& list : faces) vertices.insert(vertices.end(), list.begin(), list.end());
    for (size_t i = 4; i <= vertices.size(); i += 4) starts.push_back(int32_t(i));
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

/// Quita el temblor sin encoger (Taubin). Los puntos de la base se quedan en su plano.
void relax(Geometry& g, int rounds) {
    const size_t n = g.pointCount();
    const auto& vertices = g.vertices();
    std::vector<int32_t> count(n + 1, 0), next;
    for (size_t f = 0; f < g.primCount(); ++f)
        for (const int32_t v : g.prim(f)) ++count[size_t(v) + 1];
    std::partial_sum(count.begin(), count.end(), count.begin());
    next.resize(vertices.size());
    std::vector<int32_t> fill(count.begin(), count.end() - 1);
    for (size_t f = 0; f < g.primCount(); ++f) {
        const auto prim = g.prim(f);
        for (size_t k = 0; k < prim.size(); ++k) next[size_t(fill[size_t(prim[k])]++)] = prim[(k + 1) % prim.size()];
    }
    std::vector<Vec3> now = g.positions(), other(n);
    for (int round = 0; round < 2 * rounds; ++round) {
        const float amount = round % 2 ? -0.53f : 0.5f;
        parallelFor(n, 4096, [&](size_t i) {
            Vec3 sum = Vec3::Zero();
            for (int32_t k = count[i]; k < count[i + 1]; ++k) sum += now[size_t(next[size_t(k)])];
            const auto around = float(count[i + 1] - count[i]);
            other[i] = around > 0 ? Vec3(now[i] + (sum / around - now[i]) * amount) : now[i];
            if (now[i].y() == 0) other[i].y() = 0;
        });
        now.swap(other);
    }
    g.editPositions() = std::move(now);
}

/// Motas sueltas que deja un contorno roto.
Geometry withoutCrumbs(Geometry g) {
    const Pieces pieces = connectedPieces(g);
    if (pieces.count < 2) return g;
    std::vector<int32_t> size(size_t(pieces.count), 0);
    for (const int32_t p : pieces.ofPoint) ++size[size_t(p)];
    const int32_t least = *std::max_element(size.begin(), size.end()) / 200;
    std::vector<int32_t> number(g.pointCount(), -1), starts{0}, vertices;
    std::vector<Vec3> points;
    for (size_t f = 0; f < g.primCount(); ++f) {
        if (size[size_t(pieces.ofPrim[f])] <= least) continue;
        for (const int32_t v : g.prim(f)) {
            if (number[size_t(v)] < 0) number[size_t(v)] = int32_t(points.size()), points.push_back(g.positions()[size_t(v)]);
            vertices.push_back(number[size_t(v)]);
        }
        starts.push_back(int32_t(vertices.size()));
    }
    return Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
}

/// Cuánto sobresale cada sitio respecto a la forma hinchada, de -1 a 1, según la IA.
Plane reliefOf(const Cutout& front, const Puffed& shape, const std::stop_token& stop) {
    // La foto se le da sobre un gris parecido al objeto y con sitio alrededor.
    const int border = std::max(front.width, front.height) / 8;
    Picture photo(front.width + 2 * border, front.height + 2 * border);
    Vec3 mean = Vec3::Zero();
    float inside = 0;
    for (size_t i = 0; i < front.color.size(); ++i)
        if (front.inside[i]) mean += front.color[i], ++inside;
    mean /= std::max(inside, 1.f);
    const Vec3 back = toLinear(Vec3::Constant(mean.mean() > 0.5f ? 0.2f : 0.8f));
    for (int y = 0; y < photo.height; ++y)
        for (int x = 0; x < photo.width; ++x) {
            const int i = x - border, j = y - border;
            const bool in = i >= 0 && j >= 0 && i < front.width && j < front.height && front.inside[front.distance.index(i, j)];
            photo.at(x, y).head<3>() = in ? toLinear(front.color[front.distance.index(i, j)]) : back;
            photo.at(x, y).w() = 1;
        }
    const auto close = ai::closeness(photo, true, stop);
    const Outline& o = shape.outline;
    Plane c(o.d.width, o.d.height), weight = c, puff = c;
    double sc = 0, sp = 0, scc = 0, spp = 0, scp = 0, n = 0;
    const float wide = float(o.d.width - 9) * o.step, tall = float(o.d.height - 9) * o.step;
    const float middle = o.left + float(o.d.width - 1) * o.step / 2, top = o.top - 4 * o.step;
    for (int y = 0; y < o.d.height; ++y)
        for (int x = 0; x < o.d.width; ++x) {
            if (o.d.at(x, y) <= 1.5f * o.step) continue;
            const float px = ((o.a(x) - middle) / wide + 0.5f) * front.objectWidth() + Cutout::kMargin + float(border), py = (top - o.b(y)) / tall * front.objectHeight() + Cutout::kMargin + float(border);
            c.at(x, y) = close[photo.index(std::clamp(int(px), 0, photo.width - 1), std::clamp(int(py), 0, photo.height - 1))];
            puff.at(x, y) = std::sqrt(std::max(shape.u.at(x, y), 0.f));
            weight.at(x, y) = 1;
            const double a = double(c.at(x, y)), b = double(puff.at(x, y));
            sc += a, sp += b, scc += a * a, spp += b * b, scp += a * b, ++n;
        }
    if (n < 50) return Plane(o.d.width, o.d.height);
    // Solo se usa lo que la forma no explica, sin la inclinación general.
    const double slope = std::max(0.0, (scp - sc * sp / n) / std::max(spp - sp * sp / n, 1e-12)), base = (sc - slope * sp) / n;
    const double spread = std::sqrt(std::max(scc / n - sc * sc / n / n, 1e-9));
    Plane rest(o.d.width, o.d.height), slow = rest, norm = weight;
    for (size_t i = 0; i < rest.v.size(); ++i)
        if (weight.v[i] > 0) rest.v[i] = slow.v[i] = float((double(c.v[i]) - base - slope * double(puff.v[i])) / (2.5 * spread));
    const float wideBlur = 0.12f * float(std::max(o.d.width, o.d.height));
    soften(slow, wideBlur), soften(norm, wideBlur);
    for (size_t i = 0; i < rest.v.size(); ++i) rest.v[i] = weight.v[i] > 0 ? std::clamp(rest.v[i] - slow.v[i] / std::max(norm.v[i], 1e-3f), -1.f, 1.f) : 0;
    soften(rest, 2.5f);
    return rest;
}

/// Dos siluetas no dicen de quién es cada fondo: entre los brazos de un sillón saldría una mesa.
/// Se reparte por la altura a la que nace cada cosa, porque lo que nace a la vez suele ser lo mismo:
///  - lo que de lado sale suelto, o como una barra con aire encima y debajo, es de lo que asoma por los
///    costados a esa altura (los brazos y sus montantes, un farol en la mano), no de lo que ya venía de
///    más arriba (el respaldo);
///  - cuatro patas de frente y dos de lado son cuatro patas, no ocho: las de fuera van delante.
class Owners {
public:
    Owners(const Outline& front, const Outline& side) : tall_(std::min(front.d.height, side.d.height)), window_(tall_ / 14) {
        front_ = seen(front.d), side_ = seen(side.d);
        for (int y = 1; y < tall_; ++y) {
            descend(front_, y), descend(side_, y);
            const auto a = piecesOf(front_, y, 0.5), b = piecesOf(side_, y, 0.5);
            // Un cuerpo que nace entero en las dos vistas (el asiento) empieza de cero: lo de debajo cuelga de él.
            if (a.size() == 1 && b.size() == 1 && a[0].born > y - tall_ / 3 && std::abs(a[0].born - b[0].born) <= window_ / 2)
                for (Seen* v : {&front_, &side_})
                    for (int x = 0; x < v->width; ++x)
                        if (int& born = v->born[v->index(x, y)]; born >= 0) born = a[0].born;
        }
    }

    enum : uint8_t { Shared, Empty, Whole };
    /// Qué pasa a esa altura en cada punto (x del frente, z del lado): se reparte como siempre, no hay
    /// nada, o es de esa pieza y llega a todo el fondo de su tramo. Vacío si no hay nada que decidir.
    std::vector<uint8_t> row(int y) const {
        std::vector<uint8_t> out;
        // En el canto de arriba y en el suelo vale lo mismo que en la primera fila de dentro.
        const auto empty = [&](int q) { return piecesOf(front_, q, 0).empty() || piecesOf(side_, q, 0).empty(); };
        y = std::clamp(y, 0, tall_ - 1);
        for (int k = 0; k < 6 && empty(y); ++k) y = std::clamp(y + (y < tall_ / 2 ? 1 : -1), 0, tall_ - 1);
        const int w = front_.width, deep = side_.width;
        const auto set = [&](int x, int z, uint8_t what) {
            if (out.empty()) out.assign(size_t(w) * size_t(deep), Shared);
            uint8_t& o = out[size_t(x) * size_t(deep) + size_t(z)];
            if (o != Empty) o = what;
        };
        const auto pieces = piecesOf(front_, y, 0.25), depths = piecesOf(side_, y, 0.25);
        if (pieces.size() == 4 && depths.size() == 2)
            for (size_t p = 0; p < 4; ++p)
                for (size_t d = 0; d < 2; ++d) {
                    const bool outer = p == 0 || p == 3, ahead = d == 1;  // Z crece hacia delante
                    for (int x = pieces[p].from; x <= pieces[p].to; ++x)
                        for (int z = depths[d].from; z <= depths[d].to; ++z) set(x, z, outer == ahead ? Whole : Empty);
                }
        for (const Piece& d : depths) {
            std::vector<int> bar;
            for (int z = d.from; z <= d.to; ++z)
                if (isBar(z, y)) bar.push_back(side_.start[side_.index(z, y)]);
            int born = d.born;
            if (!bar.empty()) std::nth_element(bar.begin(), bar.begin() + int64_t(bar.size() / 2), bar.end()), born = bar[bar.size() / 2];
            else if (depths.size() < 2) continue;
            // Si nada venía de más arriba no hay reparto que hacer.
            const auto older = [&](const Seen& v, int q) { return v.born[v.index(q, y)] >= 0 && v.born[v.index(q, y)] < born - window_; };
            bool any = false;
            for (int z = 0; z < deep && !any; ++z) any = older(side_, z);
            if (!any) continue;
            for (const int way : {1, -1}) {
                std::vector<int> mine, not_;
                for (int x = way > 0 ? 0 : w - 1; x >= 0 && x < w; x += way) {
                    const int b = front_.born[front_.index(x, y)];
                    if (b < 0) continue;
                    if (older(front_, x)) not_.push_back(x);
                    else if (!not_.empty()) break;
                    else if (b <= born + window_) mine.push_back(x);
                }
                if (not_.empty() || float(mine.size()) < 0.05f * float(front_.extent)) continue;
                for (int z = d.from; z <= d.to; ++z) {
                    for (const int x : mine) set(x, z, Whole);
                    if (!older(side_, z))
                        for (const int x : not_) set(x, z, Empty);
                }
                // Y al revés: el montante no se repite al fondo, junto al respaldo.
                for (const Piece& e : depths)
                    if (e.born < born - window_)
                        for (int z = e.from; z <= e.to; ++z)
                            for (const int x : mine) set(x, z, Empty);
            }
        }
        if (out.empty()) return out;
        // Lo que roza el borde por fuera es de quien está en el borde: si no, quedaría una lámina finísima.
        const auto nearest = [y](const Seen& v) {
            std::vector<int> to(size_t(v.width));
            for (int q = 0; q < v.width; ++q) {
                to[size_t(q)] = q;
                for (const int d : {0, -1, 1, -2, 2})
                    if (q + d >= 0 && q + d < v.width && v.born[v.index(q + d, y)] >= 0) {
                        to[size_t(q)] = q + d;
                        break;
                    }
            }
            return to;
        };
        const auto xs = nearest(front_), zs = nearest(side_);
        const std::vector<uint8_t> was = out;
        for (size_t x = 0; x < xs.size(); ++x)
            for (size_t z = 0; z < zs.size(); ++z) out[x * zs.size() + z] = was[size_t(xs[x]) * zs.size() + size_t(zs[z])];
        return out;
    }

private:
    struct Piece {
        int from = 0, to = 0, born = 0;
    };
    /// Una silueta por columnas: dónde empieza y acaba el trozo de cada punto, y a qué altura nació; -1 fuera.
    struct Seen {
        int width = 0, extent = 0;
        std::vector<int> start, end, born;
        size_t index(int x, int y) const { return size_t(y) * size_t(width) + size_t(x); }
    };

    Seen seen(const Plane& d) const {
        Seen s;
        s.width = d.width;
        s.start.assign(size_t(d.width) * size_t(tall_), -1), s.end = s.start;
        int low = d.width, high = 0;
        for (int x = 0; x < d.width; ++x)
            for (int y = 0; y < tall_; ++y) {
                if (d.at(x, y) <= 0) continue;
                int to = y;
                while (to + 1 < tall_ && d.at(x, to + 1) > 0) ++to;
                for (int q = y; q <= to; ++q) s.start[s.index(x, q)] = y, s.end[s.index(x, q)] = to;
                y = to, low = std::min(low, x), high = std::max(high, x);
            }
        s.extent = std::max(high - low, 1), s.born = s.start;
        return s;
    }
    static void descend(Seen& s, int y) {
        for (int x = 0; x < s.width; ++x)
            if (const size_t i = s.index(x, y); s.born[i] >= 0 && s.born[i - size_t(s.width)] >= 0) s.born[i] = s.born[i - size_t(s.width)];
    }
    /// Los trozos de una fila, con la altura a la que nació esa parte de cada uno.
    static std::vector<Piece> piecesOf(const Seen& s, int y, double part) {
        std::vector<Piece> out;
        std::vector<int> born;
        for (int x = 0; x < s.width; ++x) {
            if (s.born[s.index(x, y)] < 0) continue;
            Piece p{x, x, 0};
            while (p.to + 1 < s.width && s.born[s.index(p.to + 1, y)] >= 0) ++p.to;
            born.assign(s.born.begin() + int64_t(s.index(p.from, y)), s.born.begin() + int64_t(s.index(p.to, y)) + 1);
            const auto at = born.begin() + int64_t(part * double(born.size() - 1));
            std::nth_element(born.begin(), at, born.end());
            p.born = *at;
            x = p.to;
            out.push_back(p);
        }
        return out;
    }
    /// ¿Hay ahí, de lado, una barra: más larga que alta, a nivel y con aire debajo?
    bool isBar(int z, int y) const {
        const size_t i = side_.index(z, y);
        const int from = side_.start[i], high = side_.end[i] - from;
        if (from < 0 || side_.end[i] > tall_ - 5 - tall_ / 40 || high > tall_ / 3) return false;
        int length = 1;
        for (const int way : {1, -1})
            for (int q = z + way; q >= 0 && q < side_.width; q += way, ++length)
                if (const int other = side_.start[side_.index(q, y)]; other < 0 || std::abs(other - from) > window_ / 3) break;
        return length > std::max(high, side_.extent * 3 / 10);
    }

    int tall_ = 0, window_ = 0;
    Seen front_, side_;
};

/// Vacía el objeto desde su boca, dejando la pared del mismo grueso por todas partes. El asa, que es
/// más fina o no llega al hueco, se queda maciza. `slope` es lo que sube la boca a lo largo del primer eje.
void hollowOut(std::vector<float>& f, const std::array<int, 3>& n, const Vec3& origin, float h, float tall, float slope, float middle, float wall, const std::stop_token& stop) {
    const size_t nx = size_t(n[0]), ny = size_t(n[1]), nz = size_t(n[2]), layer = nx * nz;
    const auto at = [&](size_t i, size_t j, size_t k) { return i + nx * (j + ny * k); };
    // Para medir la pared, el aire de encima de la boca cuenta como dentro: si no, saldría con tapa.
    std::vector<uint8_t> outside(f.size());
    parallelFor(nz, 2, [&](size_t k) {
        for (size_t i = 0; i < nx; ++i) {
            const float mouth = tall + slope * (origin.x() + float(i) * h - middle) - (slope == 0 ? 1.6f * h : 0.05f * tall);
            size_t topmost = ny;
            for (size_t j = ny; j-- > 0;)
                if (f[at(i, j, k)] > 0) { topmost = j; break; }
            const bool open = topmost < ny && origin.y() + float(topmost) * h >= mouth;
            for (size_t j = 0; j < ny; ++j) outside[at(i, j, k)] = f[at(i, j, k)] <= 0 && !(open && j > topmost);
        }
    });
    check(stop);
    // Distancia a lo de fuera: primero en cada capa y después entre capas, solo hasta donde hace falta.
    std::vector<float> flat(f.size());
    std::vector<uint8_t> plane(layer);
    std::vector<float> squared;
    for (size_t j = 0; j < ny; ++j) {
        for (size_t k = 0; k < nz; ++k)
            for (size_t i = 0; i < nx; ++i) plane[k * nx + i] = outside[at(i, j, k)];
        nearestMarked(plane, n[0], n[2], squared, nullptr);
        for (size_t k = 0; k < nz; ++k)
            for (size_t i = 0; i < nx; ++i) flat[at(i, j, k)] = squared[k * nx + i];
    }
    check(stop);
    const float cells = wall / h;
    const auto reach = std::ptrdiff_t(std::ceil(cells)) + 2;
    std::vector<float> deep(f.size());
    parallelFor(nz, 1, [&](size_t k) {
        for (size_t j = 0; j < ny; ++j)
            for (size_t i = 0; i < nx; ++i) {
                float best = float(reach * reach);
                for (std::ptrdiff_t d = -reach; d <= reach; ++d)
                    if (const std::ptrdiff_t q = std::ptrdiff_t(j) + d; q >= 0 && q < std::ptrdiff_t(ny)) best = std::min(best, flat[at(i, size_t(q), k)] + float(d * d));
                deep[at(i, j, k)] = std::sqrt(best) - 0.5f;
            }
    });
    // La distancia va de cubo en cubo: sin alisarla, la pared tendría anillos por dentro.
    for (int pass = 0; pass < 2; ++pass)
        for (const size_t jump : {size_t(1), nx, nx * ny}) {
            flat = deep;
            const size_t many = jump == 1 ? nx : jump == nx ? ny : nz;
            parallelFor(nz, 2, [&](size_t k) {
                for (size_t j = 0; j < ny; ++j)
                    for (size_t i = 0; i < nx; ++i) {
                        const size_t q = at(i, j, k), along = jump == 1 ? i : jump == nx ? j : k;
                        deep[q] = 0.5f * flat[q] + 0.25f * (flat[along > 0 ? q - jump : q] + flat[along + 1 < many ? q + jump : q]);
                    }
            });
        }
    flat = {};
    check(stop);
    // Solo se vacía lo que comunica con la boca.
    std::vector<uint8_t> cavity(f.size(), 0);
    std::vector<size_t> queue;
    const auto reaches = [&](size_t i, size_t j, size_t k) {
        const size_t q = at(i, j, k);
        if (!cavity[q] && deep[q] > cells) cavity[q] = 1, queue.push_back(q);
    };
    for (size_t k = 0; k < nz; ++k)
        for (size_t i = 0; i < nx; ++i)
            if (!outside[at(i, ny - 1, k)]) reaches(i, ny - 1, k);
    while (!queue.empty()) {
        const size_t q = queue.back(), i = q % nx, j = q / nx % ny, k = q / nx / ny;
        queue.pop_back();
        if (i > 0) reaches(i - 1, j, k);
        if (i + 1 < nx) reaches(i + 1, j, k);
        if (j > 0) reaches(i, j - 1, k);
        if (j + 1 < ny) reaches(i, j + 1, k);
        if (k > 0) reaches(i, j, k - 1);
        if (k + 1 < nz) reaches(i, j, k + 1);
    }
    // El corte pasa por donde la pared mide lo pedido, también entre dos cubos.
    parallelFor(nz, 2, [&](size_t k) {
        for (size_t j = 0; j < ny; ++j)
            for (size_t i = 0; i < nx; ++i) {
                const size_t q = at(i, j, k);
                const bool by = cavity[q] || (i > 0 && cavity[at(i - 1, j, k)]) || (i + 1 < nx && cavity[at(i + 1, j, k)]) || (j > 0 && cavity[at(i, j - 1, k)]) || (j + 1 < ny && cavity[at(i, j + 1, k)]) ||
                                (k > 0 && cavity[at(i, j, k - 1)]) || (k + 1 < nz && cavity[at(i, j, k + 1)]);
                if (by) f[q] = std::min(f[q], std::max((cells - deep[q]) * h, -3 * h));
            }
    });
}

/// Cuánto sube la boca a lo ancho, en metros por metro: una jarra es más alta por el pico.
float mouthSlope(const Outline& o, float tall) {
    double count = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int x = 0; x < o.d.width; ++x)
        for (int y = 0; y < o.d.height; ++y)
            if (o.d.at(x, y) > 0) {
                const double a = o.a(x), b = o.b(y);
                if (b > 0.85 * tall) ++count, sx += a, sy += b, sxx += a * a, sxy += a * b;
                break;
            }
    const double spread = count * sxx - sx * sx;
    return count > 3 && spread > 1e-12 ? float(std::clamp((count * sxy - sx * sy) / spread, -0.4, 0.4)) : 0.f;
}

}  // namespace

std::optional<Upright> upright(const Cutout& f) {
    // Un tramo por fila y simétrico: si no, no es un objeto torneado.
    const int tall = int(f.objectHeight()), first = Cutout::kMargin;
    if (tall < 24) return {};
    std::vector<float> half(size_t(tall), 0.f), middle(size_t(tall), 0.f);
    int broken = 0;
    for (int y = 0; y < tall; ++y) {
        int from = f.width, to = -1, count = 0;
        for (int x = 0; x < f.width; ++x)
            if (f.inside[f.distance.index(x, y + first)]) from = std::min(from, x), to = x, ++count;
        broken += count < 0.97 * (to - from + 1);
        half[size_t(y)] = std::max(0.f, float(to - from + 1) / 2), middle[size_t(y)] = float(from + to) / 2;
    }
    std::vector<float> sorted = middle;
    std::nth_element(sorted.begin(), sorted.begin() + tall / 2, sorted.end());
    const float axis = sorted[size_t(tall) / 2], widest = *std::max_element(half.begin(), half.end());
    double off = 0, all = 0;
    for (size_t y = 0; y < half.size(); ++y) off += std::abs(middle[y] - axis), all += half[y];
    if (broken > 0.02 * tall || off > 0.04 * all) return {};
    // Una boca o una base redonda y plana, vista desde arriba, es media elipse: `b` es lo que baja.
    struct Arc { float b = 0, r = 0; };
    const auto arcAt = [&](bool above) -> Arc {
        const auto row = [&](int k) { return half[size_t(above ? k : tall - 1 - k)]; };
        // Alto del contorno en cada columna.
        std::vector<float> drop(size_t(widest) + 2, float(tall));
        for (int k = tall - 1; k >= 0; --k)
            for (int x = 0; x < int(row(k)); ++x) drop[size_t(x)] = float(k);
        Arc best;
        float least = 1e9f;
        for (int b = 2; b < tall / 3; ++b) {
            const float r = row(b);
            if (r < 0.15f * widest || float(b) > 0.36f * r) continue;
            // Al acabar la elipse sigue la pared, que no puede abrirse de golpe.
            const int next = std::min(tall - 1, b + std::max(2, b / 2));
            if (std::abs(row(next) - r) > 1.0f * float(next - b) + 1) continue;
            float error = 0, worst = 0;
            int count = 0;
            for (int x = 0; float(x) < 0.93f * r; ++x, ++count) {
                const float s = (float(x) + 0.5f) / r, expected = float(b) * (1 - std::sqrt(1 - s * s));
                error += std::abs(drop[size_t(x)] - expected), worst = std::max(worst, std::abs(drop[size_t(x)] - expected));
            }
            error /= float(std::max(count, 1));
            const float score = error / float(b);
            // Un remate en el centro no es una boca.
            if (worst < 0.3f * float(b) + 1 && error < 0.13f * float(b) + 0.35f && score < least) least = score, best = {float(b), r};
        }
        return best;
    };
    const Arc mouth = arcAt(true);
    Arc base = arcAt(false);
    if (mouth.b > 0 && (base.b <= 0 || base.b / base.r > 3 * mouth.b / mouth.r + 0.05f)) {
        // Con un pie estrecho o los cantos redondos, abajo no se ve la curva: se deduce de la boca.
        base.r = std::max(half[size_t(tall) - 1 - size_t(tall) / 20], 1.f);
        base.b = 1.15f * mouth.b / mouth.r * base.r;
    }
    if (base.b <= 0) return {};
    const float down = base.b / base.r, up = mouth.b > 0 ? mouth.b / mouth.r : 0;
    if (std::max(up, down) < 0.04f) return {};  // cantos matados: ya está a su altura
    // La misma cámara tiene que explicar las dos curvas.
    if (up > 1.6f * down + 0.03f) return {};
    const float start = mouth.b, end = float(tall) - base.b;
    const int rows = int(end - start);
    if (rows < 16) return {};
    const auto radius = [&](float y) {
        const int at = std::clamp(int(y), 0, tall - 2);
        const float t = std::clamp(y - float(at), 0.f, 1.f);
        return half[size_t(at)] * (1 - t) + half[size_t(at) + 1] * t;
    };
    Upright out;
    float most = 0;
    for (int y = 0; y < rows; ++y) most = std::max(most, radius(start + float(y) + 0.5f));
    const int reach = int(std::ceil(most));
    Cutout& c = out.photo;
    c.width = 2 * reach + 2 * Cutout::kMargin, c.height = rows + 2 * Cutout::kMargin;
    c.inside.assign(size_t(c.width) * size_t(c.height), 0);
    c.color.assign(c.inside.size(), Vec3::Zero());
    for (int y = 0; y < c.height; ++y) {
        const float line = std::clamp(start + float(y - Cutout::kMargin), start, end - 1), r = std::max(radius(line), 0.5f);
        const float tilt = up + (down - up) * (line - start) / std::max(end - start, 1.f);
        for (int x = 0; x < c.width; ++x) {
            const float a = float(x) - float(c.width - 1) / 2;
            const size_t to = size_t(y) * size_t(c.width) + size_t(x);
            c.inside[to] = y >= Cutout::kMargin && y < rows + Cutout::kMargin && std::abs(a) <= r;
            const float in = std::clamp(a, -r, r), ahead = std::sqrt(std::max(r * r - in * in, 0.f));
            c.color[to] = f.sample((axis + in + 0.5f - Cutout::kMargin) / f.objectWidth(), (line + tilt * ahead + 0.5f) / f.objectHeight());
        }
    }
    c.distance = signedDistance(c.inside, c.width, c.height);
    if (mouth.b >= 3) {
        // Lo que queda dentro de la elipse de la boca es el interior.
        std::array<std::vector<float>, 3> tones;
        for (int y = 0; y < int(2 * mouth.b); ++y)
            for (int x = 0; x < f.width; ++x) {
                const float u = (float(x) - axis) / mouth.r, v = (float(y) + 0.5f - mouth.b) / mouth.b;
                if (u * u + v * v < 0.6f)
                    for (size_t k = 0; k < 3; ++k) tones[k].push_back(f.color[f.distance.index(x, y + first)][Eigen::Index(k)]);
            }
        if (!tones[0].empty()) {
            Vec3 tone;
            for (size_t k = 0; k < 3; ++k) {
                const auto half_ = tones[k].begin() + std::ptrdiff_t(tones[k].size() / 2);
                std::nth_element(tones[k].begin(), half_, tones[k].end());
                tone[Eigen::Index(k)] = *half_;
            }
            out.lining = tone;
        }
    }
    return out;
}

Geometry shapeFrom(const Views& views, const ShapeOptions& s, std::stop_token stop, const std::function<void(std::string)>& warn, ShapeInfo* info) {
    // La escala de todas sale del alto, que comparten el frente y el lado.
    const Cutout& f = views.front;
    const float tall = s.height, wide = tall * f.objectWidth() / f.objectHeight();
    float deep = 0;
    const auto percent = [](float x) { return std::to_string(int(std::lround(x * 100))) + " %"; };
    if (views.side) deep = tall * views.side->objectWidth() / views.side->objectHeight();
    if (views.top) {
        const float fromTop = wide * views.top->objectHeight() / views.top->objectWidth();
        if (!views.side) deep = fromTop;
        else if (std::abs(fromTop / deep - 1) > 0.08f)
            warn("La foto de arriba y la de lado no miden lo mismo de fondo: se separan un " + percent(std::abs(fromTop / deep - 1)) + ". Manda la de lado; mira si la de arriba tiene el frente abajo");
    }
    if (views.back) {
        const float other = tall * views.back->objectWidth() / views.back->objectHeight();
        if (std::abs(other / wide - 1) > 0.06f) warn("La foto de atrás no es igual de ancha que la de frente: se separan un " + percent(std::abs(other / wide - 1)) + ". Manda la de frente");
    }
    const float longest = std::max({wide, tall, deep}), h = longest / float(s.detail), fine = h * 0.5f, grain = std::max(fine, tall / f.objectHeight());
    Outline front = outline(f, wide, tall, fine, 0, 0);
    std::optional<Outline> side, top;
    if (views.side) {
        side = outline(*views.side, deep, tall, fine, 0, 0);
        // En la foto el frente está a la izquierda: se da la vuelta para que crezca hacia delante.
        for (int y = 0; y < side->d.height; ++y) std::reverse(side->d.v.begin() + int64_t(y) * side->d.width, side->d.v.begin() + int64_t(y + 1) * side->d.width);
    }
    if (views.top) top = outline(*views.top, wide, deep, fine, 0, -deep / 2);  // su «arriba» es -Z
    check(stop);

    float axis = 0;
    const double alike = mirrorOf(front, axis);
    const bool symmetric = s.symmetric > 0 || (s.symmetric < 0 && alike > 0.95);
    if (s.symmetric > 0 && alike < 0.85) warn("La foto de frente no parece simétrica: las dos mitades solo coinciden un " + percent(float(alike)));
    const auto symmetrical = [&](Outline& o, float middle) {
        const Outline was = o;
        for (int y = 0; y < o.d.height; ++y)
            for (int x = 0; x < o.d.width; ++x) o.d.at(x, y) = (was.at(o.a(x), was.b(y)) + was.at(2 * middle - o.a(x), was.b(y))) / 2;
    };
    if (symmetric) {
        symmetrical(front, axis);
        if (top) symmetrical(*top, axis);
    }

    // ¿Es un objeto torneado? Un solo tramo en cada fila, simétrico y, si hay más fotos, igual de lado y redondo de arriba.
    const auto single = [](const Outline& o) {
        int rows = 0, one = 0;
        for (int y = 0; y < o.d.height; ++y)
            if (const auto list = spans(o, y); !list.empty()) ++rows, one += list.size() == 1;
        return rows > 0 && one >= 0.985 * rows;
    };
    bool turned = alike > 0.955 && s.symmetric != 0 && s.roundness > 0.45f && single(front);
    if (turned && side) {
        Plane resized(front.d.width, front.d.height);
        for (int y = 0; y < resized.height; ++y)
            for (int x = 0; x < resized.width; ++x) resized.at(x, y) = side->at(front.a(x) - axis, front.b(y));
        turned = single(*side) && std::abs(deep / wide - 1) < 0.08f && overlap(front.d, resized) > 0.93;
    }
    if (top) {
        double area = 0;
        for (const float d : top->d.v) area += d > 0;
        const double filled = area * double(fine) * double(fine) / double(wide * deep);
        turned = turned && filled < 0.84 && std::abs(deep / wide - 1) < 0.12f;
    }

    // Quien hincha es la vista cuya compañera cambia con menos saltos: así el asa de una taza
    // sale con su propio grosor y no con el del cuerpo.
    const bool swap = !turned && side && jumps(front) * 1.15 < jumps(*side);
    const Outline& lead = swap ? *side : front;
    std::optional<Outline> guide;
    if (side) guide = swap ? front : *side;

    Puffed puff;
    if (turned) {
        puff = {{}, front, Plane(front.d.width, front.d.height), Plane(front.d.width, front.d.height)};
        std::vector<Span> profile;
        for (int y = 0; y < front.d.height; ++y) {
            // Las filas de fuera repiten la primera de dentro: el corte lo pone la silueta.
            int row = y;
            const int middle = front.d.height / 2;
            while (spans(front, row).empty() && row != middle) row += row < middle ? 1 : -1;
            const auto list = spans(front, row);
            profile.push_back(list.empty() ? Span{axis - fine, axis + fine} : Span{list.front().from, std::max(list.back().to, list.front().from + 2 * fine)});
        }
        // Los escalones de un punto de la foto serían ondas en la pared. Se alisan sin tocar los cambios de verdad.
        const int reach = std::max(2, int(3.5f * grain / fine));
        for (int pass = 0; pass < 3; ++pass) {
            const std::vector<Span> was = profile;
            for (int y = 0; y < front.d.height; ++y) {
                float from = 0, to = 0, count = 0;
                for (int d = 0; d <= reach && y - d >= 0 && y + d < front.d.height; ++d) {
                    const Span &p = was[size_t(y - d)], &q = was[size_t(y + d)], &here = was[size_t(y)];
                    // Una pendiente se compara con la otra mitad: así un cono sigue siendo un cono.
                    if (std::abs(p.half() + q.half() - 2 * here.half()) > 2.4f * grain || std::abs(p.half() - q.half()) > 2 * float(d) * 1.5f * fine + 2.4f * grain) break;
                    from += p.from + q.from, to += p.to + q.to, count += 2;
                }
                if (count > 0) profile[size_t(y)] = {from / count, to / count};
            }
        }
        for (int y = 0; y < front.d.height; ++y) {
            const float half = std::max(profile[size_t(y)].half(), fine), center = profile[size_t(y)].middle();
            // Donde la pared sigue igual, manda el perfil alisado; la silueta solo corta los escalones y los extremos.
            const int far_off = std::max(2, int(2 * grain / fine));
            const float before = profile[size_t(std::max(0, y - far_off))].half(), after = profile[size_t(std::min(front.d.height - 1, y + far_off))].half();
            if (const bool ends = front.d.at(front.d.width / 2, std::max(0, y - far_off)) <= 0 || front.d.at(front.d.width / 2, std::min(front.d.height - 1, y + far_off)) <= 0;
                !ends && std::max(std::abs(before - half), std::abs(after - half)) < 3 * grain)
                for (int x = 0; x < front.d.width; ++x) front.d.at(x, y) = std::max(front.d.at(x, y), std::min(front.d.at(x, y) + 1.5f * grain, half - std::abs(front.a(x) - (symmetric ? axis : center)) + 1e-6f));
            for (int x = 0; x < front.d.width; ++x) {
                const float a = front.a(x) - (symmetric ? axis : center);
                puff.u.at(x, y) = half * half - a * a, puff.middle.at(x, y) = half * half;
            }
        }
    } else puff = puffed(lead, stop);
    if (guide && !turned) {
        // Con la otra vista delante, el alto ya lo recorta ella: lo grueso de cada sitio se mira solo en
        // su fila. Si no, el canto de un tablero saldría redondeado hacia dentro.
        const Plane was = puff.u;
        parallelFor(size_t(was.height), 8, [&](size_t y) {
            for (int x = 0; x < was.width; ++x) {
                float& m = puff.middle.at(x, int(y));
                const int reach = 2 + int(1.2f * std::sqrt(std::max(m, 0.f)) / lead.step);
                float most = 0;
                for (int q = std::max(0, x - reach); q <= std::min(was.width - 1, x + reach); ++q) most = std::max(most, was.at(q, int(y)));
                if (most > 0) m = std::min(m, most);
            }
        });
    }
    check(stop);

    // Fondo de cada altura.
    std::vector<Row> rows(size_t(lead.d.height));
    float highest = 1e-9f;
    for (int y = 0; y < lead.d.height; ++y) {
        Row& r = rows[size_t(y)];
        for (int x = 0; x < lead.d.width; ++x)
            if (lead.d.at(x, y) > 0) r.peak = std::max(r.peak, std::sqrt(std::max(puff.u.at(x, y), 0.f)));
        highest = std::max(highest, r.peak);
        if (guide) r.depth = spans(*guide, y);
    }
    // Las medidas de filas seguidas tiemblan un poco: se promedian mientras no haya un salto de verdad.
    if (guide || !turned) {
        const std::vector<Row> was = rows;
        const int reach = std::max(2, int(0.012f * float(rows.size())));
        const float jump = 1.6f * lead.step;
        parallelFor(rows.size(), 16, [&](size_t y) {
            const auto follows = [&](size_t a, size_t b) {
                const Row &p = was[a], &q = was[b];
                if (p.depth.size() != q.depth.size() || (p.peak > 0) != (q.peak > 0) || std::abs(p.peak - q.peak) > jump) return false;
                for (size_t k = 0; k < p.depth.size(); ++k)
                    if (std::abs(p.depth[k].from - q.depth[k].from) > jump || std::abs(p.depth[k].to - q.depth[k].to) > jump) return false;
                return true;
            };
            Row sum = was[y];
            float count = 1;
            // Lo mismo hacia arriba que hacia abajo: así una pendiente no se corre.
            for (size_t d = 1; d <= size_t(reach) && d <= y && y + d < was.size(); ++d) {
                if (!follows(y - d + 1, y - d) || !follows(y + d - 1, y + d)) break;
                for (const Row* r : {&was[y - d], &was[y + d]}) {
                    sum.peak += r->peak;
                    for (size_t k = 0; k < sum.depth.size(); ++k) sum.depth[k].from += r->depth[k].from, sum.depth[k].to += r->depth[k].to;
                }
                count += 2;
            }
            sum.peak /= count;
            for (Span& q : sum.depth) q.from /= count, q.to /= count;
            rows[y] = std::move(sum);
        });
    }
    const float evenly = guide ? 1 : top ? deep / 2 / highest : s.thickness;
    Plane relief;
    if (s.relief && !guide && !top && !turned) {
        try {
            relief = reliefOf(f, puff, stop);
        } catch (const std::runtime_error&) {
            check(stop);
            warn("Sin el modelo de profundidad, la cara de delante sale sin relieve");
        }
        check(stop);
    }
    if (!guide && !top) deep = 2 * highest * s.thickness * 1.3f;

    // El campo: positivo dentro, y cerca de la superficie, la distancia a ella.
    const float a0 = swap ? -deep / 2 : -wide / 2, a1 = -a0, b1 = swap ? wide / 2 : deep / 2;
    const std::array<int, 3> n = {int(std::ceil((a1 - a0) / h)) + 5, int(std::ceil(tall / h)) + 5, int(std::ceil(2 * b1 / h)) + 5};
    // La base cae entre dos capas para que el corte sea limpio.
    const Vec3 origin(a0 - 2 * h, -2.5f * h, -b1 - 2 * h);
    std::vector<float> field(size_t(n[0]) * size_t(n[1]) * size_t(n[2]));
    const auto index = [&](int i, int j, int k) { return size_t(i) + size_t(n[0]) * (size_t(j) + size_t(n[1]) * size_t(k)); };
    const float power = 2 / std::max(s.roundness, 0.12f);
    const float far_ = 3 * h;
    std::optional<Owners> owners;
    if (side && !turned) owners.emplace(front, *side);
    parallelFor(size_t(n[1]), 1, [&](size_t j) {
        if (stop.stop_requested()) return;
        const float y = origin.y() + float(j) * h;
        const float inRow = std::clamp((lead.top - y) / lead.step, 0.f, float(lead.d.height - 1));
        const int above = std::min(int(inRow), lead.d.height - 2);
        const float mix = inRow - float(above);
        const Row &r0 = rows[size_t(above)], &r1 = rows[size_t(above + 1)];
        // Entre dos filas con los mismos tramos se pasa poco a poco; si no, manda la más cercana.
        Row row = mix < 0.5f ? r0 : r1;
        if (row.depth.empty() && row.peak <= 0) row = mix < 0.5f ? r1 : r0;
        if (r0.depth.size() == r1.depth.size() && r0.peak > 0 && r1.peak > 0) {
            for (size_t q = 0; q < row.depth.size(); ++q)
                row.depth[q] = {r0.depth[q].from + (r1.depth[q].from - r0.depth[q].from) * mix, r0.depth[q].to + (r1.depth[q].to - r0.depth[q].to) * mix};
            row.peak = r0.peak + (r1.peak - r0.peak) * mix;
        }
        // Centro de la fila en la vista que hincha.
        float alongMiddle = 0;
        if (swap)
            if (const auto list = spans(lead, std::clamp(int(std::lround(inRow)), 0, lead.d.height - 1)); !list.empty()) alongMiddle = (list.front().from + list.back().to) / 2;
        const auto owner = owners ? owners->row(int(std::lround((front.top - y) / front.step))) : std::vector<uint8_t>();
        const auto whose = [&](float a, float b) -> uint8_t {
            if (owner.empty()) return Owners::Shared;
            const int x = int(std::lround(((swap ? b : a) - front.left) / front.step)), z = int(std::lround(((swap ? a : b) - side->left) / side->step));
            return x < 0 || z < 0 || x >= front.d.width || z >= side->d.width ? uint8_t(Owners::Shared) : owner[size_t(x) * size_t(side->d.width) + size_t(z)];
        };
        for (int i = 0; i < n[0]; ++i) {
            const float a = origin.x() + float(i) * h, px = (a - lead.left) / lead.step, py = (lead.top - y) / lead.step;
            const float edge = lead.d.sample(px, py), u = puff.u.sample(px, py), m = std::max(puff.middle.sample(px, py), 1e-4f * h * h);
            const float root = std::sqrt(m), off = std::sqrt(std::max(1 - u / m, 0.f));  // de 0, en el eje, a 1, en el borde
            const float ahead = relief.v.empty() ? 0 : relief.sample(px, py);
            const float blunt = puff.flat.v.empty() ? 0 : puff.flat.sample(px, py);
            for (int k = 0; k < n[2]; ++k) {
                const float b = origin.z() + float(k) * h;
                float best = -far_;
                const auto part = [&](float middle, float reach_) {
                    const float offset = b - middle, half = std::max(offset > 0 ? reach_ * (1 + 0.16f * ahead) : reach_, 0.2f * h), z = std::abs(offset) / half;
                    // Lo mucho más largo que grueso es una tabla o un listón: solo se redondean los cantos.
                    const float aspect = std::clamp((std::max(half / root, root / half) - 1.8f) / 2.5f, 0.f, 1.f), p = guide ? power * (1 + 2 * aspect) : power;
                    const float across = u > m ? 1 - u / m : p == 2 ? off * off : std::pow(off, p);
                    const float g = 1 - across - (p == 2 ? z * z : std::pow(z, p));
                    // Para pasar a metros se divide por lo deprisa que cambia.
                    const float dz = p * std::pow(std::max(z, 1e-3f), p - 1) / half, da = p * std::pow(std::max(off, 1e-3f), p - 1) / root;
                    best = std::max(best, std::clamp(g / std::max(std::hypot(dz, da), 0.3f / std::max(root, half)), -far_, far_));
                };
                const uint8_t whom = whose(a, b);
                if (whom == Owners::Whole) {
                    // Una pieza con dueño ocupa todo el cruce de sus dos siluetas, con los cantos redondeados.
                    const float r = std::max(2 * h, 0.02f * tall) * std::max(s.roundness, 0.3f), p = edge, q = guide->at(b, y);
                    best = p < r && q < r ? r - std::hypot(r - p, r - q) : std::min(p, q);
                    best = std::clamp(best, -far_, far_);
                } else if (guide) {
                    // Lo delgado de una fila (el asa) tiene menos fondo que lo grueso (el cuerpo). Pero si todo es
                    // mucho más hondo que grueso es una tabla, y una tabla llega al fondo en todo su largo.
                    float widest = 0;
                    for (const Span& q : row.depth) widest = std::max(widest, q.half());
                    for (const Span& q : row.depth) {
                        const float whole = std::max(q.half(), 0.25f * h), peak = std::max(row.peak, 1e-3f * h);
                        const float own = std::clamp((3.5f - whole / peak) / 2, 0.f, 1.f), share = std::min(root / peak, 1.2f);
                        // Lo menudo junto a algo mucho mayor (la punta del ala de un gorro) es menudo también en la
                        // otra dirección: no una varilla que atraviesa el objeto.
                        if (swap && q.half() < 0.5f * widest) {
                            const float r = std::max(1.2f * q.half(), h);
                            best = std::max(best, std::clamp(r - std::hypot(a - alongMiddle, b - q.middle()), -far_, far_));
                            continue;
                        }
                        part(q.middle(), whole * (own >= 1 ? share : std::pow(share, own)));
                    }
                } else part(0, evenly * root);
                float d = std::min(best, std::clamp(edge, -far_, far_));
                // La arista de un corte inclinado sale con dientes si es viva: se redondea un poco.
                if (const float round = 1.5f * h * blunt; round > 0 && best < round && edge < round) d = std::max(d - 0.6f * round, round - std::hypot(round - best, round - edge));
                d = std::min(d, y);
                if (guide) d = std::min(d, guide->at(b, y));
                if (top) d = std::min(d, top->at(swap ? b : a, swap ? -a : -b));
                if (whom == Owners::Empty) d = std::min(d, -0.5f * h);
                field[index(i, int(j), k)] = d;
            }
        }
    });
    check(stop);
    if (s.hollow > 0) {
        const float slope = symmetric || turned ? 0 : mouthSlope(lead, tall), wall = std::clamp(s.hollow, 2.2f * h, 0.3f * std::min(wide, deep));
        // La boca inclinada llega a lo más alto por uno de sus lados.
        hollowOut(field, n, origin, h, tall - std::abs(slope) * (swap ? deep : wide) / 2, slope, 0, wall, stop);
    }
    Geometry g = surface(field, n, origin, h);
    field = {};
    if (g.primCount() == 0) throw std::runtime_error("El objeto es demasiado fino para este detalle: sube «Detalle»");
    for (Vec3& p : g.editPositions())
        if (p.y() < 0.55f * h) p.y() = 0;  // la base, plana del todo
    relax(g, 4);
    g = withoutCrumbs(std::move(g));
    if (swap) {  // de lado: su eje horizontal es Z
        for (Vec3& p : g.editPositions()) p = Vec3(p.z(), p.y(), p.x());
        auto vertices = g.vertices();
        for (size_t i = 0; i + 3 < vertices.size(); i += 4) std::swap(vertices[i + 1], vertices[i + 3]);
        const auto starts = g.primStarts();
        g.setTopology(starts, std::move(vertices));
    }
    if (info) {
        info->turned = turned, info->symmetric = symmetric;
        const Vec3 size = g.bounds().size();
        info->width = size.x(), info->depth = size.z();
    }
    return g;
}

}  // namespace ff::image3d
