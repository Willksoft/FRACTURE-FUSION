// Objetos escritos pieza a pieza. Es la forma más corta de que una persona, o una
// inteligencia artificial, haga un objeto en segundos y se pueda seguir tocando.
#include "builder.h"
#include "nodes/nodes.h"
#include "surfaces.h"
#include "words.h"

#include <algorithm>

namespace ff::nodes {
namespace {

struct Surface {
    Material material = [] {
        Material m;
        m.color = Vec3(0.6f, 0.6f, 0.6f), m.roughness = 0.5f;
        return m;
    }();
    float meters = 1;
};

std::optional<Surface> surfaceNamed(const std::string& name, const std::optional<Vec3>& color) {
    using surfaces::Kind;
    const auto image = [&](Kind kind, const Vec3& usual) { return Surface{surfaces::make(kind, color.value_or(usual)), surfaces::metersOf(kind)}; };
    const auto smooth = [&](const Vec3& usual, float roughness, float metal, float glass = 0) {
        Surface s;
        s.material.color = color.value_or(usual), s.material.roughness = roughness, s.material.metal = metal, s.material.glass = glass;
        return s;
    };
    if (name == "madera") return image(Kind::Wood, {0.5f, 0.32f, 0.19f});
    if (name == "tarima") return image(Kind::Planks, {0.62f, 0.44f, 0.29f});
    if (name == "tela") return image(Kind::Fabric, {0.45f, 0.45f, 0.47f});
    if (name == "cuero" || name == "piel") return image(Kind::Leather, {0.33f, 0.18f, 0.1f});
    if (name == "yeso") return image(Kind::Plaster, {0.85f, 0.84f, 0.81f});
    if (name == "marmol" || name == "baldosa") return image(Kind::Tiles, {0.86f, 0.85f, 0.83f});
    if (name == "cemento" || name == "piedra") return image(Kind::Concrete, {0.55f, 0.54f, 0.51f});
    if (name == "pelo" || name == "moqueta") return image(Kind::Carpet, {0.5f, 0.45f, 0.38f});
    if (name == "metal" || name == "acero") return image(Kind::Metal, {0.66f, 0.66f, 0.68f});
    if (name == "pintura" || name == "lacado") return image(Kind::Paint, {0.8f, 0.79f, 0.76f});
    if (name == "cromo") return smooth({0.86f, 0.87f, 0.88f}, 0.06f, 1);
    if (name == "laton" || name == "oro") return smooth({0.8f, 0.6f, 0.3f}, 0.25f, 1);
    if (name == "cobre") return smooth({0.75f, 0.42f, 0.28f}, 0.28f, 1);
    if (name == "plastico") return smooth({0.6f, 0.6f, 0.6f}, 0.35f, 0);
    if (name == "goma") return smooth({0.05f, 0.05f, 0.055f}, 0.8f, 0);
    if (name == "ceramica") return smooth({0.87f, 0.86f, 0.83f}, 0.12f, 0);
    if (name == "papel") return smooth({0.88f, 0.86f, 0.8f}, 0.9f, 0);
    if (name == "cera") return smooth({0.88f, 0.82f, 0.68f}, 0.45f, 0);
    if (name == "hoja") return smooth({0.13f, 0.31f, 0.1f}, 0.42f, 0);
    if (name == "tierra") return smooth({0.12f, 0.08f, 0.05f}, 1, 0);
    if (name == "vidrio" || name == "cristal") return smooth({0.97f, 0.98f, 0.98f}, 0.02f, 0, 1);
    if (name == "agua") return smooth({0.9f, 0.96f, 0.97f}, 0.01f, 0, 1);
    return {};
}

struct Piece {
    std::string shape;
    std::vector<float> n;
    Surface surface;
    float round = -1;
    Vec3 turn = Vec3::Zero();  ///< Grados: inclina (X), gira (Y), ladea (Z).
    int copies = 1;
    Vec3 step = Vec3::Zero();
    bool mirror = false;
};

Piece parse(const std::string& line, const std::function<void(const std::string&)>& wrong) {
    const auto list = words::split(line);
    Piece piece;
    piece.shape = words::plain(list[0]);
    size_t i = 1;
    for (; i < list.size(); ++i) {
        const auto v = words::number(list[i]);
        if (!v) break;
        if (std::abs(*v) > 1000) wrong("«" + list[i] + "» es demasiado grande: las medidas van en metros");
        piece.n.push_back(float(*v));
    }
    const auto take = [&](const std::string& option) {
        const auto v = ++i < list.size() ? words::number(list[i]) : std::nullopt;
        if (!v) wrong("detrás de «" + option + "» va un número");
        return float(*v);
    };
    std::string material = "plastico";
    std::optional<Vec3> color;
    float light = 0, rough = -1;
    for (; i < list.size(); ++i) {
        const std::string w = words::plain(list[i]);
        if (w == "de" || w == "color" || w == "y" || w == "en") continue;
        if (w == "redondo" || w == "borde") piece.round = take(w);
        else if (w == "gira") piece.turn.y() = take(w);
        else if (w == "inclina") piece.turn.x() = take(w);
        else if (w == "ladea") piece.turn.z() = take(w);
        else if (w == "brilla") light = take(w);
        else if (w == "rugoso") rough = take(w);
        else if (w == "espejo") piece.mirror = true;
        else if (w == "repite") {
            piece.copies = int(take(w));
            if (piece.copies < 1 || piece.copies > 500) wrong("se puede repetir de 1 a 500 veces");
            for (int a = 0; a < 3; ++a) piece.step[a] = take(w);
        } else if (surfaceNamed(w, {}) && !(words::color(w) && material != "plastico")) material = w;
        else if (const auto c = words::color(w)) color = c;
        else if (w == "claro" || w == "clara") color = color.value_or(Vec3(0.5f, 0.5f, 0.5f)) * 0.55f + Vec3::Constant(0.42f);
        else if (w == "oscuro" || w == "oscura") color = color.value_or(Vec3(0.5f, 0.5f, 0.5f)) * 0.42f;
        else wrong("no conozco «" + list[i] + "». Vale un material (madera, metal, tela, vidrio...), un color, o «redondo», «gira», «inclina», «ladea», «brilla», «rugoso», «repite», «espejo»");
    }
    piece.surface = *surfaceNamed(material, color);
    piece.surface.material.emission = light;
    if (rough >= 0) piece.surface.material.roughness = std::min(rough, 1.f);
    return piece;
}

Eigen::Matrix3f rotation(const Vec3& degrees) {
    const Vec3 r = degrees * float(kPi / 180);
    return (Eigen::AngleAxisf(r.y(), Vec3::UnitY()) * Eigen::AngleAxisf(r.x(), Vec3::UnitX()) * Eigen::AngleAxisf(r.z(), Vec3::UnitZ())).toRotationMatrix();
}

/// La pieza con su punto de apoyo en el origen, y dónde va ese punto.
std::pair<Geometry, Vec3> build(const Piece& p, const std::function<void(const std::string&)>& wrong) {
    Builder b;
    const Material& m = p.surface.material;
    const float meters = p.surface.meters;
    const auto want = [&](size_t least, size_t most, const char* what) {
        if (p.n.size() < least || p.n.size() > most) wrong(std::string("«") + p.shape + "» necesita " + what);
    };
    const auto size = [&](size_t i) {
        if (!(p.n[i] > 0)) wrong("las medidas tienen que ser mayores que 0");
        return p.n[i];
    };
    const Vec3 at = p.n.size() >= 3 ? Vec3(p.n[0], p.n[1], p.n[2]) : Vec3(Vec3::Zero());
    if (p.shape == "caja" || p.shape == "cojin") {
        want(6, 6, "seis números: X Y Z de la base, y ancho, alto y fondo");
        const Vec3 s(size(3), size(4), size(5)), lo(-s.x() / 2, 0, -s.z() / 2), hi(s.x() / 2, s.y(), s.z() / 2);
        if (p.shape == "caja") b.box(lo, hi, m, meters, p.round >= 0 ? p.round : std::min(0.004f, 0.06f * s.minCoeff()));
        else b.cushion(lo, hi, m, meters);
        return {std::move(b.out), at};
    }
    if (p.shape == "cilindro" || p.shape == "cono") {
        want(5, 6, "cinco números: X Y Z de la base, radio y alto (y, si quieres, el radio de arriba)");
        const float r = size(3), h = size(4), top = p.n.size() > 5 ? std::max(p.n[5], 1e-4f) : p.shape == "cono" ? 1e-4f : r;
        const float round = std::min({p.round >= 0 ? p.round : 0.003f, 0.45f * h, 0.45f * r, 0.45f * std::max(top, 1e-4f)});
        std::vector<Vec2> profile;
        for (int k = 0; k <= 3; ++k) {
            const float a = float(kPi) / 2 * float(k) / 3;
            profile.push_back({r - round * (1 - std::sin(a)), round * (1 - std::cos(a))});
        }
        for (int k = 0; k <= 3; ++k) {
            const float a = float(kPi) / 2 * float(k) / 3;
            profile.push_back({top - round * (1 - std::cos(a)), h - round * (1 - std::sin(a))});
        }
        b.turned(Vec3::Zero(), profile, m, meters, 48);
        return {std::move(b.out), at};
    }
    if (p.shape == "esfera") {
        want(4, 6, "cuatro números: X Y Z del centro y radio (o tres radios: X, Y y Z)");
        const float rx = size(3), ry = p.n.size() > 4 ? size(4) : rx, rz = p.n.size() > 5 ? size(5) : rx;
        std::vector<Vec2> profile;
        for (int k = 0; k <= 24; ++k) {
            const float a = float(kPi) * float(k) / 24;
            profile.push_back({std::max(1e-4f, std::sin(a)), -std::cos(a)});
        }
        // Las medidas se dan antes de poner la imagen, para que no se estire.
        Builder ball;
        ball.turned(Vec3::Zero(), profile, m, meters, 48);
        for (Vec3& v : ball.out.editPositions()) v = v.cwiseProduct(Vec3(rx, ry, rz));
        ball.out.points.remove(attr::rest);
        b.add(std::move(ball.out), m, meters);
        return {std::move(b.out), at};
    }
    if (p.shape == "torno") {
        if (p.n.size() < 7 || p.n.size() % 2 == 0) wrong("«torno» necesita X Y Z de la base y, de abajo arriba, parejas de radio y altura");
        std::vector<Vec2> profile;
        for (size_t i = 3; i < p.n.size(); i += 2) profile.push_back({std::max(p.n[i], 1e-4f), p.n[i + 1]});
        // Los puntos se unen con una curva, menos donde se repiten.
        std::vector<Vec2> smooth;
        for (size_t i = 0; i + 1 < profile.size(); ++i) {
            const Vec2 q0 = profile[i > 0 ? i - 1 : 0], q1 = profile[i], q2 = profile[i + 1], q3 = profile[std::min(i + 2, profile.size() - 1)];
            for (int k = 0; k < 6; ++k) {
                const float t = float(k) / 6, t2 = t * t, t3 = t2 * t;
                Vec2 v = 0.5f * (2 * q1 + (q2 - q0) * t + (2 * q0 - 5 * q1 + 4 * q2 - q3) * t2 + (3 * q1 - q0 - 3 * q2 + q3) * t3);
                v.x() = std::max(v.x(), 1e-4f);
                if (smooth.empty() || (v - smooth.back()).norm() > 1e-5f) smooth.push_back(v);
            }
        }
        smooth.push_back(profile.back());
        b.turned(Vec3::Zero(), smooth, m, meters, 48);
        return {std::move(b.out), at};
    }
    if (p.shape == "tubo") {
        if (p.n.size() < 7 || p.n.size() % 3 != 1) wrong("«tubo» necesita el radio y, detrás, los puntos por los que pasa: X Y Z X Y Z...");
        const Vec3 first(p.n[1], p.n[2], p.n[3]);
        std::vector<Vec3> path;
        for (size_t i = 1; i < p.n.size(); i += 3) {
            const Vec3 q = Vec3(p.n[i], p.n[i + 1], p.n[i + 2]) - first;
            if (path.empty() || (q - path.back()).norm() > 1e-5f) path.push_back(q);
        }
        if (path.size() < 2) wrong("los puntos del tubo están en el mismo sitio");
        b.tube(path, size(0), m, meters);
        return {std::move(b.out), first};
    }
    wrong("no conozco la forma «" + p.shape + "». Vale caja, cojín, cilindro, cono, esfera, torno o tubo");
    return {};
}

Geometry object(CookContext& c) {
    Geometry out;
    int line = 0;
    for (const std::string& text : words::lines(c.getString("parts"))) {
        ++line;
        if (text.empty() || text[0] == '#') continue;
        c.checkCancelled();
        const auto wrong = [&](const std::string& why) { throw CookError("Renglón " + std::to_string(line) + ": " + why); };
        const Piece piece = parse(text, wrong);
        const auto [shape, at] = build(piece, wrong);
        const Eigen::Matrix3f turn = rotation(piece.turn);
        for (int copy = 0; copy < piece.copies; ++copy)
            for (int side = 0; side < (piece.mirror ? 2 : 1); ++side) {
                Geometry g = shape;
                keepRest(g);
                const Vec3 place = at + piece.step * float(copy);
                for (Vec3& v : g.editPositions()) {
                    v = turn * v + place;
                    if (side) v.x() = -v.x();
                }
                if (side) {  // reflejada: las caras se invierten para que sigan mirando hacia fuera
                    auto vertices = g.vertices();
                    const auto starts = g.primStarts();
                    for (size_t i = 0; i + 1 < starts.size(); ++i) std::reverse(vertices.begin() + starts[i], vertices.begin() + starts[i + 1]);
                    g.setTopology(starts, std::move(vertices));
                }
                out.append(g);
            }
        if (out.pointCount() > 5'000'000) wrong("el objeto tiene demasiadas piezas");
    }
    if (out.pointCount() == 0) c.warn("Escribe al menos una pieza, como «caja 0 0 0 1 0,5 0,5 madera»");
    const Vec3 at = c.getVec3("position");
    const Eigen::Matrix3f turn = rotation({0, float(c.getFloat("turn")), 0});
    const float size = float(c.getFloat("size"));
    if (out.pointCount()) keepRest(out);
    for (Vec3& v : out.editPositions()) v = at + turn * (v * size);
    return out;
}

}  // namespace

void registerObject(Registry& registry) {
    registry.add({.id = "object", .label = "Objeto por piezas", .category = category::cinema,
                  .description = "Cualquier objeto, escrito pieza a pieza en metros. Lo puede escribir la IA por ti: descríbelo en el panel Estudio.",
                  .inputs = {},
                  .params = {ParamSpec::text("parts", "Piezas", "# Una taza\ntorno 0 0 0 0,03 0 0,04 0,01 0,042 0,09 0,038 0,09 0,035 0,012 0,001 0,01 ceramica roja\ntubo 0,005 0,04 0,075 0 0,066 0,07 0 0,066 0,03 0 0,038 0,02 0 ceramica roja\n")
                                 .tip("Una pieza por renglón: caja X Y Z ancho alto fondo · cojín (igual) · cilindro X Y Z radio alto [radio de arriba] · esfera X Y Z radio · "
                                      "torno X Y Z radio altura radio altura... · tubo radio X Y Z X Y Z...\nDetrás, material y color: madera, metal, cromo, latón, tela, cuero, "
                                      "vidrio, cerámica, plástico, goma, papel, piedra, mármol...\nY si hace falta: redondo 0,02 · gira 30 · inclina 10 · ladea 10 · brilla 3 · rugoso 0,3 · repite 4 0,1 0 0 · espejo"),
                             ParamSpec::vector("position", "Posición", Vec3(0, 0, 0), -5, 5), ParamSpec::real("turn", "Giro (grados)", 0, -180, 180),
                             ParamSpec::real("size", "Tamaño", 1, 0.1, 3).limits(0.0001, 1000)},
                  .cook = object});
}

}  // namespace ff::nodes
