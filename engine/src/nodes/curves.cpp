#include "ff/look.h"
#include "ff/mesh_ops.h"
#include "ff/nearest.h"
#include "noise.h"
#include "nodes/nodes.h"
#include "parallel.h"
#include "random.h"
#include "scatter.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>

namespace ff::nodes {
namespace {

constexpr size_t kMaxPoints = 20'000'000;

Geometry curves(std::vector<Vec3> points, std::vector<int32_t> id, bool closed) {
    Geometry g = Geometry::fromPoints(std::move(points));
    g.points.edit<int32_t>(attr::curve) = std::move(id);
    if (closed) std::ranges::fill(g.points.edit<int32_t>(attr::closed), 1);
    return g;
}

std::vector<Vec3> parsePoints(const std::string& text) {
    std::vector<Vec3> points;
    std::istringstream lines(text);
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number) {
        std::replace(line.begin(), line.end(), ',', ' ');
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        std::istringstream in(line);
        in.imbue(std::locale::classic());
        Vec3 p;
        std::string rest;
        if (!(in >> p.x() >> p.y() >> p.z()) || in >> rest || !p.allFinite())
            throw CookError("Línea " + std::to_string(number) + ": hacen falta tres números, como 1 0.5 2");
        points.push_back(p);
    }
    return points;
}

Geometry makeCurve(CookContext& c) {
    const std::string& shape = c.getString("shape");
    const int n = c.getInt("points");
    const double radius = c.getFloat("radius"), height = c.getFloat("height"), turns = c.getFloat("turns");
    bool closed = false;
    std::vector<Vec3> points;
    if (shape == "points") {
        const std::vector<Vec3> knots = parsePoints(c.getString("path"));
        closed = c.getBool("closed") && knots.size() > 2;
        if (knots.size() < 2) throw CookError("Hacen falta al menos dos puntos, uno por línea");
        if (!c.getBool("smooth")) {
            points = knots;
        } else {
            // Catmull-Rom: la curva pasa por todos los puntos.
            const auto count = int(knots.size()), spans = closed ? count : count - 1;
            const auto at = [&](int i) { return knots[size_t(closed ? (i + count) % count : std::clamp(i, 0, count - 1))]; };
            const int total = std::max(n, spans + 1);
            for (int i = 0; i < total; ++i) {
                const double u = double(i) * spans / (closed ? total : total - 1);
                const int k = std::min(int(u), spans - 1);
                const auto t = float(u - k);
                const Vec3 a = at(k - 1), b = at(k), d = at(k + 1), e = at(k + 2);
                points.push_back(0.5f * (2 * b + (d - a) * t + (2 * a - 5 * b + 4 * d - e) * t * t + (3 * b - a - 3 * d + e) * t * t * t));
            }
        }
    } else {
        closed = shape == "circle";
        for (int i = 0; i < n; ++i) {
            const double t = double(i) / (closed ? n : n - 1), a = 2 * kPi * t * (closed ? 1 : turns);
            if (shape == "line") points.push_back(Vec3(0, float(height * t), 0));
            else points.push_back(Vec3d(radius * std::cos(a), closed ? 0 : height * t, -radius * std::sin(a)).cast<float>());
        }
    }
    const Vec3 center = c.getVec3("center");
    for (Vec3& p : points) p += center;
    std::vector<int32_t> id(points.size(), 0);
    return curves(std::move(points), std::move(id), closed);
}

Geometry edgesToCurves(CookContext& c) {
    const Geometry& g = c.input(0);
    std::set<std::pair<int32_t, int32_t>> edges;
    for (size_t f = 0; f < g.primCount(); ++f) {
        const auto p = g.prim(f);
        for (size_t k = 0; k < p.size(); ++k) edges.insert(std::minmax(p[k], p[(k + 1) % p.size()]));
    }
    std::vector<int32_t> rows, id;
    for (const auto& [a, b] : edges) {
        rows.insert(rows.end(), {a, b});
        id.insert(id.end(), 2, int32_t(rows.size() / 2 - 1));
    }
    Geometry out;
    out.points = g.points.gather(rows);
    out.points.edit<int32_t>(attr::curve) = std::move(id);
    out.points.remove(attr::piece);
    out.detail = g.detail;
    return out;
}

// --- Barrer -----------------------------------------------------------------

struct Run {
    size_t first, count;
    bool closed;
};

Geometry sweep(CookContext& c) {
    const Geometry& g = c.input(0);
    const auto* id = g.points.find<int32_t>(attr::curve);
    if (g.pointCount() > 0 && !id) throw CookError("Conecta una curva, por ejemplo de los nodos Curva, Hierba o Árbol");
    const auto* closed = g.points.find<int32_t>(attr::closed);
    const auto* size = c.getBool("use_size") ? g.points.find<float>(attr::size) : nullptr;
    const auto* color = g.points.find<Vec3>(attr::color);
    const auto radius = float(c.getFloat("radius")), tip = float(c.getFloat("tip"));
    const auto twist = float(c.getFloat("twist") * kPi / 180);
    const int sides = c.getInt("sides");
    const bool ribbon = sides == 2, caps = c.getBool("caps") && !ribbon;

    std::vector<Run> runs;
    for (size_t i = 0; i < g.pointCount();) {
        size_t j = i;
        while (j < g.pointCount() && (*id)[j] == (*id)[i]) ++j;
        if (j - i >= 2 && (*id)[i] >= 0) runs.push_back({i, j - i, closed && (*closed)[i] && j - i >= 3});
        i = j;
    }
    // Cada curva sabe de antemano dónde van sus puntos y caras.
    std::vector<size_t> pointAt(runs.size() + 1, 0), faceAt(runs.size() + 1, 0), vertexAt(runs.size() + 1, 0);
    for (size_t r = 0; r < runs.size(); ++r) {
        const size_t rings = runs[r].closed ? runs[r].count : runs[r].count - 1, around = ribbon ? 1 : size_t(sides);
        const size_t ends = caps && !runs[r].closed ? 2 : 0;
        pointAt[r + 1] = pointAt[r] + runs[r].count * size_t(sides);
        faceAt[r + 1] = faceAt[r] + rings * around + ends;
        vertexAt[r + 1] = vertexAt[r] + rings * around * 4 + ends * size_t(sides);
    }
    if (vertexAt.back() > 8 * kMaxPoints) throw CookError("Saldrían demasiadas caras. Baja los lados o el número de curvas");
    std::vector<Vec3> points(pointAt.back());
    std::vector<int32_t> starts(faceAt.back() + 1, 0), vertices(vertexAt.back()), rows(points.size()), piece(points.size()), facePiece(faceAt.back());
    std::vector<int32_t> faceRow(faceAt.back());

    parallelFor(runs.size(), 16, [&](size_t r) {
        if (r % 256 == 0) c.checkCancelled();
        const Run run = runs[r];
        const auto at = [&](size_t k) -> const Vec3& { return g.positions()[run.first + k % run.count]; };
        std::vector<Vec3> tangent(run.count), up(run.count);
        for (size_t k = 0; k < run.count; ++k) {
            const Vec3 back = k > 0 || run.closed ? Vec3(at(k) - at(k + run.count - 1)) : Vec3(Vec3::Zero());
            const Vec3 ahead = k + 1 < run.count || run.closed ? Vec3(at(k + 1) - at(k)) : Vec3(Vec3::Zero());
            tangent[k] = (back.normalized() + ahead.normalized()).normalized();
            if (!(tangent[k].squaredNorm() > 0.5f)) tangent[k] = k > 0 ? tangent[k - 1] : Vec3(Vec3::UnitY());
        }
        // El marco se arrastra a lo largo de la curva sin girar sobre ella.
        Vec3 side = tangent[0].unitOrthogonal();
        for (size_t k = 0; k < run.count; ++k) {
            if (k > 0) side = Eigen::Quaternionf::FromTwoVectors(tangent[k - 1], tangent[k]) * side;
            side = (side - tangent[k] * side.dot(tangent[k])).normalized();
            up[k] = side;
        }
        float fix = 0;
        if (run.closed) {
            // Al dar la vuelta no coincide con el principio: el giro se reparte.
            Vec3 last = Eigen::Quaternionf::FromTwoVectors(tangent.back(), tangent[0]) * up.back();
            fix = std::atan2(last.cross(up[0]).dot(tangent[0]), last.dot(up[0]));
        }
        for (size_t k = 0; k < run.count; ++k) {
            const float t = float(k) / float(run.closed ? run.count : run.count - 1);
            const float base = size ? (*size)[run.first + k] / 2 * radius / 0.05f : radius;
            const float w = std::max(base * (run.closed ? 1 : 1 + (tip - 1) * t), 0.f), turn = (twist + fix) * t;
            const Vec3 x = up[k], y = tangent[k].cross(x);
            for (size_t s = 0; s < size_t(sides); ++s) {
                const float a = turn + float(2 * kPi * double(s) / sides);
                const size_t p = pointAt[r] + k * size_t(sides) + s;
                points[p] = at(k) + (x * std::cos(a) + y * std::sin(a)) * w;
                rows[p] = int32_t(run.first + k);
                piece[p] = int32_t(r);
            }
        }
        size_t face = faceAt[r], vertex = vertexAt[r];
        const auto corner = [&](size_t k, size_t s) {
            return int32_t(pointAt[r] + (k % run.count) * size_t(sides) + s % size_t(sides));
        };
        const auto close = [&](size_t k) {
            facePiece[face] = int32_t(r);
            faceRow[face] = int32_t(run.first + k);
            starts[++face] = int32_t(vertex);
        };
        const size_t rings = run.closed ? run.count : run.count - 1;
        for (size_t k = 0; k < rings; ++k)
            for (size_t s = 0; s < (ribbon ? 1 : size_t(sides)); ++s) {
                for (int32_t v : {corner(k, s), corner(k, s + 1), corner(k + 1, s + 1), corner(k + 1, s)}) vertices[vertex++] = v;
                close(k);
            }
        if (caps && !run.closed) {
            for (size_t s = size_t(sides); s-- > 0;) vertices[vertex++] = corner(0, s);
            close(0);
            for (size_t s = 0; s < size_t(sides); ++s) vertices[vertex++] = corner(run.count - 1, s);
            close(run.count - 1);
        }
    });

    Geometry out;
    out.points = g.points.gather(rows);
    for (const auto name : {attr::curve, attr::closed, attr::size, attr::age}) out.points.remove(name);
    out.editPositions() = std::move(points);
    out.points.edit<int32_t>(attr::piece) = std::move(piece);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims.edit<int32_t>(attr::piece) = std::move(facePiece);
    if (color) {
        // El color de la curva pasa a ser el del material.
        setMaterial(out, {}, "all");
        auto& paint = out.prims.edit<Vec3>(attr::color);
        for (size_t f = 0; f < paint.size(); ++f) paint[f] = (*color)[size_t(faceRow[f])];
    }
    out.detail = g.detail;
    return out;
}

// --- Crecer -----------------------------------------------------------------

Geometry grow(CookContext& c) {
    const Geometry& g = c.input(0);
    const TriMesh mesh = triangulate(g);
    if (mesh.tris.empty()) throw CookError("Hace falta una superficie con caras");
    const auto seed = uint64_t(c.getInt("seed"));
    const auto segments = size_t(c.getInt("segments"));
    const std::vector<Vec3> roots = scatterOnSurface(mesh, c.getInt("count"), seed, maskOf(c, g));
    if (roots.size() * (segments + 1) > kMaxPoints) throw CookError("Saldrían demasiados puntos. Baja la cantidad o los tramos");
    const Nearest surface(g);
    const std::vector<Vec3> normals = pointNormals(g);
    const double length = c.getFloat("length"), vary = c.getFloat("variation"), width = c.getFloat("width"), upright = c.getFloat("upright");
    const double gravity = c.getFloat("gravity"), noise = c.getFloat("noise"), wind = c.getFloat("wind"), minUp = c.getFloat("min_up");
    const Vec3 rootColor = c.getVec3("root_color"), tipColor = c.getVec3("tip_color");

    const size_t each = segments + 1;
    std::vector<Vec3> points(roots.size() * each), colors(points.size());
    std::vector<int32_t> id(points.size());
    std::vector<float> size(points.size());
    std::vector<uint8_t> skipped(points.size(), 0);
    parallelFor(roots.size(), 256, [&](size_t i) {
        if (i % 1024 == 0) c.checkCancelled();
        Random random(seed + 77, i);
        const auto s = surface.surface(roots[i]);
        Vec3d normal = Vec3d::Zero();
        for (size_t k = 0; k < 3; ++k) normal += double(s.weights[int(k)]) * normals[size_t(s.points[k])].cast<double>();
        normal.normalize();
        const double tall = length * (1 - vary * random.unit()), shade = 0.75 + 0.5 * random.unit();
        // Inclinación propia de cada brizna.
        const double turn = random.unit() * 2 * kPi, lean = 0.35 * noise * random.unit();
        Vec3d direction = (normal * (1 - upright) + Vec3d::UnitY() * upright + Vec3d(std::cos(turn), 0, std::sin(turn)) * lean).normalized();
        Vec3d p = roots[i].cast<double>();
        const double step = tall / double(segments);
        for (size_t k = 0; k < each; ++k) {
            const double t = double(k) / double(segments);
            const size_t at = i * each + k;
            points[at] = p.cast<float>();
            colors[at] = ((rootColor + (tipColor - rootColor) * float(t)) * float(shade)).cwiseMin(1.f);
            size[at] = float(width * (1 - 0.85 * t));
            id[at] = int32_t(i);
            skipped[at] = normal.y() < minUp;
            Vec3d push = -Vec3d::UnitY() * gravity * t;
            if (noise > 0) {
                const Vec3d where = p / std::max(length, 1e-6) * 0.7;
                for (int a = 0; a < 3; ++a) push[a] += noise * t * fractalNoise(where, 2, seed + uint64_t(a) + 5);
            }
            if (wind > 0) {
                // Una ráfaga que recorre el terreno.
                const double gust = 0.6 + fractalNoise(roots[i].cast<double>() * 0.35 - Vec3d(1.2, 0, 0.4) * c.seconds(), 2, seed + 9);
                const double flutter = 0.15 * std::sin(9 * c.seconds() + turn);
                push += Vec3d(1, -0.2, 0.35) * wind * t * (gust + flutter);
            }
            direction = (direction + push / double(segments) * 2).normalized();
            p += direction * step;
        }
    });
    Geometry out = curves(std::move(points), std::move(id), false);
    out.points.edit<float>(attr::size) = std::move(size);
    out.points.edit<Vec3>(attr::color) = std::move(colors);
    out.detail = g.detail;
    if (std::ranges::find(skipped, 1) == skipped.end()) return out;
    Geometry kept;
    std::vector<int32_t> rows;
    for (size_t i = 0; i < skipped.size(); ++i)
        if (!skipped[i]) rows.push_back(int32_t(i));
    kept.points = out.points.gather(rows);
    kept.detail = g.detail;
    return kept;
}

}  // namespace

void separateCurves(Geometry& copies, size_t rowsPerCopy) {
    if (!copies.points.find<int32_t>(attr::curve) || rowsPerCopy == 0 || copies.pointCount() == 0) return;
    auto& ids = copies.points.edit<int32_t>(attr::curve);
    const auto each = uint32_t(std::max(-1, *std::max_element(ids.begin(), ids.end()))) + 1;
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] >= 0) ids[i] = int32_t((uint32_t(ids[i]) + uint32_t(i / rowsPerCopy) * each) & 0x7fffffffu);
}

void registerCurves(Registry& registry) {
    registry.add({.id = "curve", .label = "Curva", .category = category::create,
                  .description = "Línea, círculo, espiral o recorrido por puntos. Con Barrer se convierte en tubo, cuerda o cinta.",
                  .inputs = {},
                  .params = {ParamSpec::choice("shape", "Forma", {{"spiral", "Espiral"}, {"circle", "Círculo"}, {"line", "Línea"}, {"points", "Por puntos"}}),
                             ParamSpec::real("radius", "Radio", 1, 0, 5).limits(0, 1e5),
                             ParamSpec::real("height", "Altura", 2, 0, 10),
                             ParamSpec::real("turns", "Vueltas", 4, 0, 20).limits(-1000, 1000),
                             ParamSpec::integer("points", "Puntos", 100, 3, 500).limits(3, 100000),
                             ParamSpec::vector("center", "Posición", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::text("path", "Puntos del recorrido", "0 0 0\n1 1 0\n2 0 1\n3 1 0")
                                 .tip("Uno por línea: X Y Z."),
                             ParamSpec::boolean("smooth", "Recorrido suave", true), ParamSpec::boolean("closed", "Recorrido cerrado", false)},
                  .cook = makeCurve});
    registry.add({.id = "edges_to_curves", .label = "Aristas a curvas", .category = category::modify,
                  .description = "Convierte cada arista en una curva. Con Barrer da una estructura de barras.", .inputs = {{"Malla"}},
                  .params = {}, .cook = edgesToCurves});
    registry.add({.id = "sweep", .label = "Barrer", .category = category::create,
                  .description = "Convierte curvas en tubos, cuerdas o cintas.", .inputs = {{"Curvas"}},
                  .params = {ParamSpec::real("radius", "Radio", 0.05, 0.001, 1).limits(0, 1e4)
                                 .tip("Si la curva ya trae grosor, 0.05 lo deja igual y 0.1 lo dobla."),
                             ParamSpec::boolean("use_size", "Usar el grosor de la curva", true),
                             ParamSpec::real("tip", "Grosor del final", 1, 0, 2).limits(0, 1000),
                             ParamSpec::real("twist", "Retorcer (grados)", 0, -720, 720),
                             ParamSpec::integer("sides", "Lados", 8, 2, 32).limits(2, 512).tip("2: cinta plana, para hierba."),
                             ParamSpec::boolean("caps", "Tapar los extremos", true)},
                  .cook = sweep});
    registry.add({.id = "grow", .label = "Hierba y pelo", .category = category::create,
                  .description = "Hace crecer curvas sobre una superficie. Conéctalo a Barrer con 2 o 3 lados.", .inputs = {{"Superficie"}},
                  .params = {ParamSpec::integer("count", "Cantidad", 3000, 1, 100000).limits(1, 5e6),
                             ParamSpec::real("length", "Longitud", 0.3, 0.01, 2).limits(1e-4, 1e4),
                             ParamSpec::real("variation", "Variación", 0.5, 0, 1).limits(0, 1),
                             ParamSpec::real("width", "Grosor", 0.012, 0.001, 0.1).limits(0, 1e3),
                             ParamSpec::integer("segments", "Tramos", 5, 1, 20).limits(1, 200),
                             ParamSpec::real("upright", "Crecer hacia arriba", 0.3, 0, 1).limits(0, 1),
                             ParamSpec::real("gravity", "Caída", 0.5, 0, 3).limits(-100, 100),
                             ParamSpec::real("noise", "Desorden", 0.8, 0, 3).limits(0, 100),
                             ParamSpec::real("wind", "Viento", 0, 0, 3).limits(0, 100),
                             ParamSpec::real("min_up", "Solo donde es llano", -1, -1, 1).limits(-1, 1)
                                 .tip("-1: en todas partes. 0.8: solo en lo casi horizontal."),
                             ParamSpec::vector("root_color", "Color de la raíz", Vec3(0.12f, 0.22f, 0.05f), 0, 1).limits(0, 1),
                             ParamSpec::vector("tip_color", "Color de la punta", Vec3(0.5f, 0.62f, 0.2f), 0, 1).limits(0, 1),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9), maskedParam()},
                  .cook = grow,
                  .usesTime = [](const ParamMap& p) { return std::get<double>(p.at("wind")) > 0; }});
}

}  // namespace ff::nodes
