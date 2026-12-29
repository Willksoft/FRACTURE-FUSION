// Afinar los números de un objeto escrito por piezas hasta que su silueta caiga sobre la de las fotos.
#include "ff/likeness.h"

#include "image3d/raster.h"
#include "image3d/silhouette.h"
#include "nodes/object_parts.h"
#include "parallel.h"
#include "words.h"

#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace ff::likeness {
namespace {

using namespace image3d;
using nodes::parts::Piece;

/// A qué se refiere un número. Los de la misma clase y el mismo valor se mueven juntos.
enum class Kind { X, Y, Z, Radius, Angle, StepX, StepY, StepZ };

/// Sitio de un número: en el texto y en la pieza.
struct Number {
    size_t line = 0, at = 0, length = 0;
    int slot = 0;  ///< Índice en `Piece::n`; 100 a 102, giro en X, Y y Z; 200 a 202, separación.
    Kind kind = Kind::X;
    bool size = false;  ///< Tiene que ser mayor que cero.
    float first = 0;
};

struct Line {
    std::string text;
    Piece piece;
    bool used = false;
};

float& valueOf(Piece& p, int slot) { return slot >= 200 ? p.step[slot - 200] : slot >= 100 ? p.turn[slot - 100] : p.n[size_t(slot)]; }

Kind kindOf(const std::string& shape, size_t i, bool& size) {
    size = false;
    if (shape == "tubo") {
        if (i == 0) return size = true, Kind::Radius;
        return Kind(int((i - 1) % 3));
    }
    if (i < 3) return Kind(int(i));
    size = true;
    if (shape == "caja" || shape == "cojin") return Kind(int(i - 3));
    if (shape == "esfera") return i == 4 ? Kind::Y : Kind::Radius;
    if (shape == "torno") return (i - 3) % 2 ? (size = false, Kind::Y) : Kind::Radius;
    return i == 4 ? Kind::Y : Kind::Radius;
}

/// Los números de un renglón que se pueden mover, con su sitio en el texto.
void collect(const Line& l, size_t line, std::vector<Number>& out) {
    std::vector<std::pair<size_t, size_t>> tokens;
    for (size_t i = 0; i < l.text.size();) {
        while (i < l.text.size() && std::isspace(uint8_t(l.text[i]))) ++i;
        const size_t from = i;
        while (i < l.text.size() && !std::isspace(uint8_t(l.text[i]))) ++i;
        if (i > from) tokens.emplace_back(from, i - from);
    }
    const auto word = [&](size_t t) { return l.text.substr(tokens[t].first, tokens[t].second); };
    const auto add = [&](size_t t, int slot, Kind kind, bool size) {
        Piece copy = l.piece;
        out.push_back({line, tokens[t].first, tokens[t].second, slot, kind, size, valueOf(copy, slot)});
    };
    size_t t = 1;
    for (; t < tokens.size() && t - 1 < l.piece.n.size(); ++t) {
        bool size = false;
        const Kind kind = kindOf(l.piece.shape, t - 1, size);
        add(t, int(t - 1), kind, size);
    }
    for (; t + 1 < tokens.size(); ++t) {
        const std::string w = words::plain(word(t));
        if (w == "inclina") add(++t, 100, Kind::Angle, false);
        else if (w == "gira") add(++t, 101, Kind::Angle, false);
        else if (w == "ladea") add(++t, 102, Kind::Angle, false);
        else if (w == "repite" && t + 4 < tokens.size()) {
            for (int a = 0; a < 3; ++a) add(t + 2 + size_t(a), 200 + a, Kind(int(Kind::StepX) + a), false);
            t += 4;
        }
    }
}

/// Una foto a la escala del objeto y cuántas piezas tapan cada punto.
struct Shot {
    View view = View::Front;
    Ortho camera;
    std::vector<uint8_t> wanted;
    std::vector<float> penalty;  ///< Lo que cuesta equivocarse en cada punto: más, cuanto más lejos del contorno.
    std::vector<int16_t> cover;
    double area = 1;
    std::vector<std::vector<int32_t>> stamps;  ///< Puntos que tapa cada renglón.
};

/// Puntos que tapa una pieza, sin repetir y en orden.
std::vector<int32_t> stamp(const Geometry& g, const Ortho& c) {
    std::vector<uint8_t> mask(size_t(c.width) * size_t(c.height), 0);
    std::vector<Vec2> flat(g.pointCount());
    for (size_t i = 0; i < flat.size(); ++i) flat[i] = c.pixel(g.positions()[i]);
    int top = c.height, bottom = -1;
    for (size_t f = 0; f < g.primCount(); ++f) {
        const auto prim = g.prim(f);
        for (size_t k = 1; k + 1 < prim.size(); ++k) {
            const Vec2 &p = flat[size_t(prim[0])], &q = flat[size_t(prim[k])], &r = flat[size_t(prim[k + 1])];
            const float low = std::min({p.y(), q.y(), r.y()}), high = std::max({p.y(), q.y(), r.y()});
            const int y0 = std::max(0, int(std::ceil(low))), y1 = std::min(c.height - 1, int(std::floor(high)));
            for (int y = y0; y <= y1; ++y) {
                float from = 1e30f, to = -1e30f;
                const auto cross = [&](const Vec2& a, const Vec2& b) {
                    const float h = float(y);
                    if ((a.y() <= h) == (b.y() <= h) && a.y() != h && b.y() != h) return;
                    if (a.y() == b.y()) {
                        from = std::min({from, a.x(), b.x()}), to = std::max({to, a.x(), b.x()});
                        return;
                    }
                    const float s = (h - a.y()) / (b.y() - a.y());
                    if (s < 0 || s > 1) return;
                    const float x = a.x() + (b.x() - a.x()) * s;
                    from = std::min(from, x), to = std::max(to, x);
                };
                cross(p, q), cross(q, r), cross(r, p);
                const int x0 = std::max(0, int(std::ceil(from))), x1 = std::min(c.width - 1, int(std::floor(to)));
                if (x0 > x1) continue;
                std::fill(mask.begin() + int64_t(y) * c.width + x0, mask.begin() + int64_t(y) * c.width + x1 + 1, uint8_t(1));
                top = std::min(top, y), bottom = std::max(bottom, y);
            }
        }
    }
    std::vector<int32_t> out;
    for (int32_t i = top * c.width; i < (bottom + 1) * c.width; ++i)
        if (mask[size_t(i)]) out.push_back(i);
    return out;
}

std::string written(float value, const std::string& before) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4f", double(value));
    std::string s = text;
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    if (s == "-0") s = "0";
    if (before.find('.') == std::string::npos)
        if (const size_t dot = s.find('.'); dot != std::string::npos) s[dot] = ',';
    return s;
}

}  // namespace

FitResult fit(const std::string& parts, std::span<const Target> targets, const FitOptions& o, std::stop_token stop, const std::function<void(double)>& progress) {
    const auto began = std::chrono::steady_clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
    if (targets.empty()) throw std::runtime_error("Falta la imagen de referencia");
    std::vector<Line> lines;
    std::vector<Number> numbers;
    for (std::string& text : words::lines(parts)) {
        Line l;
        l.text = std::move(text);
        if (!l.text.empty() && l.text[0] != '#') {
            const auto where = "Renglón " + std::to_string(lines.size() + 1) + ": ";
            l.piece = nodes::parts::parse(l.text, [&](const std::string& why) { throw std::runtime_error(where + why); });
            l.piece.surface = {};  // aquí solo importa la forma
            l.used = true;
            collect(l, lines.size(), numbers);
        }
        lines.push_back(std::move(l));
    }
    struct Rejected {};
    const auto build = [&](size_t i, bool explain) {
        return nodes::parts::made(lines[i].piece, [&](const std::string& why) {
            if (explain) throw std::runtime_error("Renglón " + std::to_string(i + 1) + ": " + why);
            throw Rejected{};
        });
    };
    std::vector<Geometry> shapes(lines.size());
    Bounds box;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!lines[i].used) continue;
        shapes[i] = build(i, true);
        for (const Vec3& p : shapes[i].positions()) box.expand(p);
    }
    if (!box.valid()) throw std::runtime_error("El objeto está vacío: escribe al menos una pieza");
    const float tall = box.size().y();
    if (!(tall > 0)) throw std::runtime_error("El objeto no tiene alto");

    // Las fotos, a la escala del objeto: el alto manda.
    constexpr int kTall = 260;
    std::vector<Shot> shots;
    std::vector<Cutout> cuts;
    float wide = box.size().x();
    for (const Target& t : targets) {
        cuts.push_back(cutOut(t.picture, o.cut, std::string("La imagen de ") + nameOf(t.view), stop, [](const std::string&) {}));
        if (t.view == View::Front || t.view == View::Back) wide = tall * cuts.back().objectWidth() / cuts.back().objectHeight();
    }
    for (size_t k = 0; k < targets.size(); ++k) {
        const Cutout& cut = cuts[k];
        Shot s;
        s.view = targets[k].view;
        const bool top = s.view == View::Top;
        const float scale = top ? wide / cut.objectWidth() : tall / cut.objectHeight();  // metros por punto de la foto
        const float step = std::max(tall, scale * cut.objectHeight()) / kTall;
        const Vec3 middle = box.center();
        s.camera = Ortho::around(s.view, box, step, 0);
        const float photoWide = cut.objectWidth() * scale, photoTall = cut.objectHeight() * scale;
        const float modelWide = float(s.camera.width) * step, modelTall = float(s.camera.height) * step;
        s.camera.width = int(std::max(photoWide, modelWide) * 1.3f / step) + 8;
        s.camera.height = int(std::max(photoTall, modelTall) * 1.2f / step) + 8;
        s.camera.left = middle.dot(s.camera.right) - float(s.camera.width) * step / 2;
        const float foot = top ? middle.dot(s.camera.up) - photoTall / 2 : box.min.y();
        s.camera.top = top ? middle.dot(s.camera.up) + float(s.camera.height) * step / 2 : foot + photoTall + (float(s.camera.height) * step - photoTall) / 2;
        const auto place = [&](float shift) {
            std::vector<uint8_t> wanted(size_t(s.camera.width) * size_t(s.camera.height), 0);
            for (int y = 0; y < s.camera.height; ++y)
                for (int x = 0; x < s.camera.width; ++x) {
                    const float right = (float(x) + 0.5f - float(s.camera.width) / 2) * step - shift, up = s.camera.top - (float(y) + 0.5f) * step - foot;
                    const float px = right / scale + cut.objectWidth() / 2 + Cutout::kMargin - 0.5f, py = (photoTall - up) / scale + Cutout::kMargin - 0.5f;
                    if (px >= 0 && py >= 0 && px <= float(cut.width - 1) && py <= float(cut.height - 1)) wanted[size_t(y) * size_t(s.camera.width) + size_t(x)] = cut.distance.sample(px, py) > 0;
                }
            return wanted;
        };
        s.cover.assign(size_t(s.camera.width) * size_t(s.camera.height), 0);
        s.stamps.resize(lines.size());
        for (size_t i = 0; i < lines.size(); ++i) {
            if (!lines[i].used) continue;
            s.stamps[i] = stamp(shapes[i], s.camera);
            for (const int32_t p : s.stamps[i]) ++s.cover[size_t(p)];
        }
        // La foto no dice dónde está el centro del objeto: se prueba a correrla.
        // Si los dos son simétricos no hay duda, y correrla solo engañaría.
        const auto even = [&](const auto& mask) {
            size_t same = 0, any = 0;
            for (int y = 0; y < s.camera.height; ++y)
                for (int x = 0; x < s.camera.width; ++x) {
                    const bool a = mask[size_t(y * s.camera.width + x)] > 0, b = mask[size_t(y * s.camera.width + s.camera.width - 1 - x)] > 0;
                    same += a && b, any += a || b;
                }
            return double(same) > 0.9 * double(any);
        };
        const int reach = even(s.cover) && even(place(0)) ? 0 : 14;
        double best = -1;
        for (int q = -reach; q <= reach; ++q) {
            auto wanted = place(0.015f * float(q) * photoWide);
            size_t both = 0, any = 0;
            for (size_t i = 0; i < wanted.size(); ++i) both += wanted[i] && s.cover[i] > 0, any += wanted[i] || s.cover[i] > 0;
            if (const double score = double(both) / double(std::max<size_t>(any, 1)) - 1e-3 * std::abs(q); score > best) best = score, s.wanted = std::move(wanted);
        }
        const Plane d = signedDistance(s.wanted, s.camera.width, s.camera.height, 0);
        s.penalty.resize(d.v.size());
        for (size_t i = 0; i < d.v.size(); ++i) s.penalty[i] = 1 + std::min(std::abs(d.v[i]), 40.f) / 6;
        s.area = std::max(1.0, double(std::count(s.wanted.begin(), s.wanted.end(), uint8_t(1))));
        shots.push_back(std::move(s));
    }
    const auto silhouette = [&] {
        double sum = 0;
        for (const Shot& s : shots) {
            size_t both = 0, any = 0;
            for (size_t i = 0; i < s.wanted.size(); ++i) both += s.wanted[i] && s.cover[i] > 0, any += s.wanted[i] || s.cover[i] > 0;
            sum += double(both) / double(std::max<size_t>(any, 1));
        }
        return sum / double(shots.size());
    };
    double cost = 0;
    for (const Shot& s : shots)
        for (size_t i = 0; i < s.wanted.size(); ++i)
            if ((s.cover[i] > 0) != (s.wanted[i] != 0)) cost += double(s.penalty[i]) / s.area;

    FitResult out;
    out.before = silhouette();

    /// Números que se mueven a la vez, cada uno en su sentido.
    struct Move {
        std::vector<std::pair<size_t, float>> who;
        bool angle = false;
        float step = 0;
        bool size = false;  ///< Cambia el tamaño de una pieza, y no solo su sitio.
    };
    const auto movesOf = [&](bool together) {
        std::map<std::tuple<int, long, long>, std::vector<size_t>> groups;
        std::map<std::pair<size_t, int>, const std::vector<size_t>*> ofSlot;
        for (size_t i = 0; i < numbers.size(); ++i) {
            const Number& q = numbers[i];
            if (q.first == 0) continue;  // un cero dice «centrado» o «en el suelo»: se respeta
            const long size = std::lround(std::abs(double(q.first)) * 1e5);
            groups[{int(q.kind), size, together ? 0 : long(q.line) + 1}].push_back(i);
        }
        for (const auto& [key, group] : groups)
            for (const size_t i : group) ofSlot[{numbers[i].line, numbers[i].slot}] = &group;
        std::vector<Move> moves;
        const auto add = [&](std::initializer_list<std::pair<const std::vector<size_t>*, float>> list) {
            Move m;
            std::set<size_t> seen;
            for (const auto& [group, amount] : list)
                for (const size_t i : *group) {
                    if (!seen.insert(i).second) return;
                    m.who.emplace_back(i, amount * (numbers[i].first < 0 ? -1.f : 1.f));
                    m.angle = numbers[i].kind == Kind::Angle;
                    m.size = m.size || numbers[i].size;
                }
            m.step = m.angle ? 6.f : (together ? 0.06f : 0.02f) * tall;
            moves.push_back(std::move(m));
        };
        for (const auto& [key, group] : groups) add({{&group, 1.f}});
        // En una caja, mover un lado sin mover el de enfrente son dos números a la vez.
        for (size_t l = 0; l < lines.size(); ++l) {
            if (!lines[l].used) continue;
            const bool box_ = lines[l].piece.shape == "caja" || lines[l].piece.shape == "cojin", round = lines[l].piece.shape == "cilindro" || lines[l].piece.shape == "cono";
            const auto find = [&](int slot) { const auto it = ofSlot.find({l, slot}); return it == ofSlot.end() ? nullptr : it->second; };
            if (box_)
                for (const int a : {0, 2})
                    if (const auto *p = find(a), *s = find(a + 3); p && s) add({{p, 0.5f}, {s, 1.f}}), add({{p, 0.5f}, {s, -1.f}});
            if (box_ || round)
                if (const auto *p = find(1), *s = find(4); p && s) add({{p, 1.f}, {s, -1.f}});
        }
        return moves;
    };

    const auto finished = [&] { return stop.stop_requested() || elapsed() > o.seconds; };
    /// Prueba a mover y se queda con ello si mejora lo bastante.
    const auto attempt = [&](const Move& m, float amount, double least) {
        std::vector<std::pair<size_t, float>> undo;
        std::set<size_t> touched;
        bool possible = true;
        for (const auto& [i, way] : m.who) {
            const Number& q = numbers[i];
            float& v = valueOf(lines[q.line].piece, q.slot);
            undo.emplace_back(i, v);
            v += amount * way;
            touched.insert(q.line);
            // Una pieza no se arregla dejándola en nada: su sitio estará en otro lado.
            if (q.size && v < 0.3f * q.first) possible = false;
            // Ni medidas negativas ni piezas que cambien de lado.
            if (q.kind != Kind::Angle && (q.first > 0 ? v < 0.0008f * tall : v > -0.0008f * tall)) possible = false;
        }
        const auto restore = [&] {
            for (const auto& [i, v] : undo) valueOf(lines[numbers[i].line].piece, numbers[i].slot) = v;
        };
        ++out.tries;
        std::vector<std::vector<std::vector<int32_t>>> fresh;
        try {
            if (!possible) throw Rejected{};
            for (const size_t l : touched) {
                const Geometry g = build(l, false);
                auto& list = fresh.emplace_back();
                for (const Shot& s : shots) list.push_back(stamp(g, s.camera));
            }
        } catch (const Rejected&) {
            restore();
            return false;
        }
        const auto swap = [&](bool in) {
            // Solo cambia el coste donde cambia si está tapado.
            double change = 0;
            for (size_t k = 0; k < shots.size(); ++k) {
                Shot& s = shots[k];
                const auto put = [&](const std::vector<int32_t>& points, int16_t way) {
                    for (const int32_t p : points) {
                        int16_t& c = s.cover[size_t(p)];
                        const bool was = c > 0;
                        c = int16_t(c + way);
                        if (was != (c > 0)) change += ((c > 0) != (s.wanted[size_t(p)] != 0) ? 1 : -1) * double(s.penalty[size_t(p)]) / s.area;
                    }
                };
                size_t t = 0;
                for (const size_t l : touched) {
                    put(in ? s.stamps[l] : fresh[t][k], -1);
                    put(in ? fresh[t][k] : s.stamps[l], 1);
                    ++t;
                }
            }
            return change;
        };
        const double change = swap(true);
        // Alejarse del boceto tiene un pequeño precio: lo que la foto no ve se queda como estaba.
        const double price = 1e-5 * double(std::abs(amount)) / (m.angle ? 6.0 : double(tall));
        if (change + price < -least) {
            size_t t = 0;
            for (const size_t l : touched) {
                for (size_t k = 0; k < shots.size(); ++k) shots[k].stamps[l] = std::move(fresh[t][k]);
                ++t;
            }
            cost += change;
            return true;
        }
        swap(false);
        restore();
        return false;
    };

    const double pixel = 1.5 / shots.front().area;
    const auto settle = [&](std::vector<Move> moves, int rounds, double least) {
        for (int round = 0; round < rounds && !finished(); ++round) {
            bool alive = false;
            for (Move& m : moves) {
                if (finished()) break;
                const float smallest = m.angle ? 0.3f : 0.0015f * tall;
                if (std::abs(m.step) < smallest) continue;
                alive = true;
                if (attempt(m, m.step, least)) m.step *= 1.4f;
                else if (attempt(m, -m.step, least)) m.step *= -1.4f;
                else m.step *= 0.5f;
                if (progress) progress(std::min(0.99, elapsed() / o.seconds));
            }
            if (!alive) break;
        }
    };
    // De lo grande a lo pequeño. Primero el ancho y el fondo totales, que no se buscan: se miden.
    for (const Kind kind : {Kind::X, Kind::Z}) {
        float ratio = 0;
        for (const Shot& s : shots) {
            const Vec3 axis = Vec3::Unit(int(kind));
            const bool across = std::abs(s.camera.right.dot(axis)) > 0.5f, along = std::abs(s.camera.up.dot(axis)) > 0.5f;
            if (ratio > 0 || (!across && !along)) continue;
            const auto extent = [&](const auto& mask) {
                int from = INT_MAX, to = -1;
                for (int y = 0; y < s.camera.height; ++y)
                    for (int x = 0; x < s.camera.width; ++x)
                        if (mask[size_t(y) * size_t(s.camera.width) + size_t(x)] > 0) from = std::min(from, across ? x : y), to = std::max(to, across ? x : y);
                return float(to - from + 1);
            };
            ratio = std::clamp(extent(s.wanted) / std::max(extent(s.cover), 1.f), 0.35f, 3.f);
        }
        if (ratio == 0 || std::abs(ratio - 1) < 0.02f) continue;
        Move m;
        for (size_t i = 0; i < numbers.size(); ++i)
            if (const Kind own = numbers[i].kind; numbers[i].first != 0 && (own == kind || int(own) == int(kind) + int(Kind::StepX))) m.who.emplace_back(i, numbers[i].first / tall);
        if (!m.who.empty() && !finished()) attempt(m, (ratio - 1) * tall, -1e9);
    }
    // ...después el sitio de cada pieza, y luego también su tamaño.
    std::vector<Move> places = movesOf(true);
    std::erase_if(places, [](const Move& m) { return m.size || m.angle; });
    settle(std::move(places), 10, pixel);
    settle(movesOf(true), 60, pixel);
    // Lo que iba junto se suelta solo si se gana bastante.
    settle(movesOf(false), 20, 0.01);

    // De vuelta al texto, de derecha a izquierda para no mover los sitios.
    std::vector<std::string> text;
    for (const Line& l : lines) text.push_back(l.text);
    std::map<size_t, std::string> changed;
    for (size_t i = numbers.size(); i-- > 0;) {
        const Number& q = numbers[i];
        const float v = valueOf(lines[q.line].piece, q.slot);
        if (std::abs(v - q.first) < 5e-5f) continue;
        std::string& t = text[q.line];
        const std::string was = t.substr(q.at, q.length), now = written(v, was);
        if (now == was) continue;
        t.replace(q.at, q.length, now);
        std::string& c = changed[q.line];
        c = was + " → " + now + (c.empty() ? "" : "; " + c);
    }
    for (const auto& [line, c] : changed) out.changes.push_back("Renglón " + std::to_string(line + 1) + ": " + c);
    for (size_t i = 0; i < text.size(); ++i) out.parts += (i ? "\n" : "") + text[i];
    out.after = silhouette();
    if (progress) progress(1);
    return out;
}

}  // namespace ff::likeness
