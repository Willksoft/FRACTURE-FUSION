#include "expression.h"
#include "ff/inside.h"
#include "ff/mesh_ops.h"
#include "ff/nearest.h"
#include "fluid/grid.h"
#include "nodes/nodes.h"
#include "parallel.h"
#include "random.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

namespace ff::nodes {
namespace {

using expression::Over;

uint64_t directed(int32_t a, int32_t b) { return uint64_t(uint32_t(a)) << 32 | uint32_t(b); }

Vec3 faceNormal(const Geometry& g, size_t f) {
    const auto p = g.prim(f);
    Vec3d sum = Vec3d::Zero();
    for (size_t k = 1; k + 1 < p.size(); ++k) {
        const Vec3d o = g.positions()[size_t(p[0])].cast<double>();
        sum += (g.positions()[size_t(p[k])].cast<double>() - o).cross(g.positions()[size_t(p[k + 1])].cast<double>() - o);
    }
    return sum.normalized().cast<float>();
}

/// Caras que cumplen la condición; vacía, todas.
std::vector<uint8_t> chosenFaces(CookContext& c, std::string_view param) {
    const std::string& text = c.getString(param);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return std::vector<uint8_t>(c.input(0).primCount(), 1);
    return expression::test(c, text, Over::Prims);
}

// --- Extruir ----------------------------------------------------------------

Geometry extrude(CookContext& c) {
    const Geometry& g = c.input(0);
    if (g.primCount() == 0) throw CookError("Para extruir hacen falta caras");
    const auto distance = float(c.getFloat("distance")), inset = float(c.getFloat("inset"));
    const bool together = c.getString("mode") == "together";
    const std::vector<uint8_t> chosen = chosenFaces(c, "faces");

    std::vector<int32_t> pointRows(g.pointCount()), primRows, starts{0}, vertices;
    for (size_t i = 0; i < pointRows.size(); ++i) pointRows[i] = int32_t(i);
    std::vector<Vec3> positions = g.positions();
    const auto face = [&](auto&& corners, size_t from) {
        vertices.insert(vertices.end(), std::begin(corners), std::end(corners));
        starts.push_back(int32_t(vertices.size()));
        primRows.push_back(int32_t(from));
    };
    const auto addPoint = [&](int32_t from, const Vec3& at) {
        pointRows.push_back(from);
        positions.push_back(at);
        return int32_t(positions.size() - 1);
    };
    for (size_t f = 0; f < g.primCount(); ++f)
        if (!chosen[f]) face(g.prim(f), f);

    std::vector<int32_t> top;
    if (!together) {
        for (size_t f = 0; f < g.primCount(); ++f) {
            if (f % 4096 == 0) c.checkCancelled();
            const auto p = g.prim(f);
            if (!chosen[f] || p.empty()) continue;
            Vec3 center = Vec3::Zero();
            for (int32_t v : p) center += g.positions()[size_t(v)] / float(p.size());
            const Vec3 push = faceNormal(g, f) * distance;
            top.clear();
            for (int32_t v : p) {
                const Vec3& at = g.positions()[size_t(v)];
                top.push_back(addPoint(v, at + (center - at) * inset + push));
            }
            for (size_t k = 0; k < p.size(); ++k) {
                const size_t n = (k + 1) % p.size();
                face(std::array{p[k], p[n], top[n], top[k]}, f);
            }
            face(top, f);
        }
    } else {
        // Cada punto se desplaza lo justo para que las caras vecinas se alejen
        // todas la misma distancia.
        std::vector<Vec3> normals(g.pointCount(), Vec3::Zero()), faces(g.primCount(), Vec3::Zero());
        std::vector<std::vector<int32_t>> around(g.pointCount());
        std::set<uint64_t> sides;
        for (size_t f = 0; f < g.primCount(); ++f) {
            if (!chosen[f]) continue;
            faces[f] = faceNormal(g, f);
            const auto p = g.prim(f);
            for (size_t k = 0; k < p.size(); ++k) {
                normals[size_t(p[k])] += faces[f];
                around[size_t(p[k])].push_back(int32_t(f));
                sides.insert(directed(p[k], p[(k + 1) % p.size()]));
            }
        }
        top.assign(g.pointCount(), -1);
        for (size_t v = 0; v < g.pointCount(); ++v) {
            if (around[v].empty()) continue;
            const Vec3 n = normals[v].normalized();
            float facing = 0;
            for (int32_t f : around[v]) facing += n.dot(faces[size_t(f)]) / float(around[v].size());
            top[v] = addPoint(int32_t(v), g.positions()[v] + n * (distance / std::max(facing, 0.3f)));
        }
        const bool all = std::find(chosen.begin(), chosen.end(), 0) == chosen.end();
        const bool back = all && !isClosed(g);
        std::vector<int32_t> corners;
        for (size_t f = 0; f < g.primCount(); ++f) {
            if (!chosen[f]) continue;
            const auto p = g.prim(f);
            corners.clear();
            for (int32_t v : p) corners.push_back(top[size_t(v)]);
            face(corners, f);
            if (back) {
                corners.assign(p.rbegin(), p.rend());
                face(corners, f);
            }
            for (size_t k = 0; k < p.size(); ++k) {
                const int32_t a = p[k], b = p[(k + 1) % p.size()];
                if (!sides.contains(directed(b, a))) face(std::array{a, b, top[size_t(b)], top[size_t(a)]}, f);
            }
        }
        // Hacia dentro, la forma con grosor queda del revés.
        if (back && distance < 0)
            for (size_t i = 0; i + 1 < starts.size(); ++i) std::reverse(vertices.begin() + starts[i], vertices.begin() + starts[i + 1]);
    }
    Geometry out;
    out.points = g.points.gather(pointRows);
    out.editPositions() = std::move(positions);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(primRows);
    out.detail = g.detail;
    out.volumes = g.volumes;
    // Los puntos de debajo de las caras movidas pueden quedarse sin ninguna.
    std::vector<uint8_t> unused(out.pointCount(), 0);
    for (int32_t v : g.vertices()) unused[size_t(v)] = 1;
    for (int32_t v : out.vertices()) unused[size_t(v)] = 0;
    return withoutPoints(out, unused);
}

// --- Deformar ---------------------------------------------------------------

Geometry deform(CookContext& c) {
    Geometry g = c.input(0);
    const std::string& type = c.getString("type");
    const int up = c.getString("axis") == "x" ? 0 : c.getString("axis") == "y" ? 1 : 2;
    const int side = type == "bend" && up == 0 ? 1 : (up + 2) % 3, other = 3 - up - side;
    const double angle = c.getFloat("angle") * kPi / 180, factor = c.getFloat("factor");
    const Bounds box = g.bounds();
    const Vec3d low = box.min.cast<double>(), center = box.center().cast<double>();
    const double length = box.valid() ? double(box.size()[up]) : 0;
    if (!(length > 0)) return g;
    auto& points = g.editPositions();
    parallelFor(points.size(), 4096, [&](size_t i) {
        Vec3d p = points[i].cast<double>();
        const double t = (p[up] - low[up]) / length, x = p[side] - center[side], y = p[other] - center[other];
        if (type == "taper") {
            const double s = 1 + (factor - 1) * t;
            p[side] = center[side] + x * s;
            p[other] = center[other] + y * s;
        } else if (type == "twist") {
            const double a = angle * t;
            p[side] = center[side] + x * std::cos(a) - y * std::sin(a);
            p[other] = center[other] + x * std::sin(a) + y * std::cos(a);
        } else if (std::abs(angle) > 1e-6) {
            // El eje se convierte en un arco de la misma longitud.
            const double r = length / angle, a = angle * t;
            p[side] = center[side] + r - (r - x) * std::cos(a);
            p[up] = low[up] + (r - x) * std::sin(a);
        }
        points[i] = p.cast<float>();
    });
    return g;
}

// --- Borrar -----------------------------------------------------------------

Geometry erase(CookContext& c) {
    const Geometry& g = c.input(0);
    const std::string& how = c.getString("how");
    // Lo que no tiene caras, como unas partículas, se borra punto a punto.
    const bool prims = c.getString("what") == "prims" && g.primCount() > 0;
    std::vector<uint8_t> chosen(prims ? g.primCount() : g.pointCount(), 0);
    if (how == "condition") {
        chosen = expression::test(c, c.getString("condition"), prims ? Over::Prims : Over::Points);
    } else if (how == "random") {
        const auto seed = uint64_t(c.getInt("seed"));
        for (size_t i = 0; i < chosen.size(); ++i) chosen[i] = Random(seed, i).unit() < c.getFloat("amount");
    } else {
        const Vec3 center = c.getVec3("center"), half = c.getVec3("size") / 2;
        for (size_t i = 0; i < chosen.size(); ++i) {
            Vec3 p = Vec3::Zero();
            if (prims)
                for (int32_t v : g.prim(i)) p += g.positions()[size_t(v)] / float(g.prim(i).size());
            else
                p = g.positions()[i];
            const Vec3 d = (p - center).cwiseAbs();
            chosen[i] = how == "box" ? (d.array() <= half.array()).all() : d.cwiseQuotient(half.cwiseMax(1e-9f)).squaredNorm() <= 1;
        }
    }
    if (c.getBool("invert"))
        for (uint8_t& x : chosen) x = !x;
    return prims ? withoutPrims(g, chosen, true) : withoutPoints(g, chosen);
}

// --- Repetir y reflejar -----------------------------------------------------

Geometry repeat(CookContext& c) {
    const Geometry& g = c.input(0);
    const int count = c.getInt("count");
    if (double(count) * double(g.pointCount() + g.vertexCount()) > 1e8) throw CookError("Saldrían demasiados puntos. Baja el número de copias");
    const Vec3d move = c.getVec3("translate").cast<double>(), angles = c.getVec3("rotate").cast<double>() * (kPi / 180);
    const double scale = c.getFloat("scale");
    using Eigen::AngleAxisd;
    const Eigen::Matrix3d step = scale * (AngleAxisd(angles.z(), Vec3d::UnitZ()) * AngleAxisd(angles.y(), Vec3d::UnitY()) *
                                          AngleAxisd(angles.x(), Vec3d::UnitX())).toRotationMatrix();
    int32_t pieces = 0;
    const std::vector<int32_t> piece = pieceOfPoint(g, pieces);
    std::vector<int32_t> pointRows, primRows, starts{0}, vertices, pointPiece;
    std::vector<Vec3> positions;
    Eigen::Matrix3d turn = Eigen::Matrix3d::Identity();
    Vec3d offset = Vec3d::Zero();
    for (int k = 0; k < count; ++k) {
        c.checkCancelled();
        const auto base = int32_t(positions.size());
        for (size_t i = 0; i < g.pointCount(); ++i) {
            positions.push_back((turn * g.positions()[i].cast<double>() + offset).cast<float>());
            pointRows.push_back(int32_t(i));
            pointPiece.push_back(piece[i] + k * pieces);
        }
        for (size_t f = 0; f < g.primCount(); ++f) {
            for (int32_t v : g.prim(f)) vertices.push_back(base + v);
            starts.push_back(int32_t(vertices.size()));
            primRows.push_back(int32_t(f));
        }
        offset = step * offset + move;
        turn = step * turn;
    }
    Geometry out;
    out.points = g.points.gather(pointRows);
    out.editPositions() = std::move(positions);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(primRows);
    out.detail = g.detail;
    auto& facePiece = out.prims.edit<int32_t>(attr::piece);
    for (size_t f = 0; f < facePiece.size(); ++f)
        if (!out.prim(f).empty()) facePiece[f] = pointPiece[size_t(out.prim(f)[0])];
    out.points.edit<int32_t>(attr::piece) = std::move(pointPiece);
    separateCurves(out, g.pointCount());
    return out;
}

Geometry mirror(CookContext& c) {
    const Geometry& g = c.input(0);
    const int axis = c.getString("axis") == "x" ? 0 : c.getString("axis") == "y" ? 1 : 2;
    const auto at = float(c.getFloat("position"));
    const float touch = 1e-5f * std::max(g.bounds().diagonal(), 1e-3f);
    const auto* curve = g.points.find<int32_t>(attr::curve);
    const auto* piece = g.points.find<int32_t>(attr::piece);
    std::set<int32_t> joined;
    // Los puntos del plano se comparten entre las dos mitades, que quedan unidas.
    // Los de las curvas no: cada una necesita los suyos, seguidos.
    std::vector<int32_t> pointRows, primRows, starts{0}, vertices, twin(g.pointCount());
    std::vector<Vec3> positions = g.positions();
    for (size_t i = 0; i < g.pointCount(); ++i) pointRows.push_back(int32_t(i));
    for (size_t i = 0; i < g.pointCount(); ++i) {
        Vec3 p = positions[i];
        if (std::abs(p[axis] - at) <= touch && !(curve && (*curve)[i] >= 0)) {
            if (piece) joined.insert((*piece)[i]);
            twin[i] = int32_t(i);
            continue;
        }
        p[axis] = 2 * at - p[axis];
        twin[i] = int32_t(positions.size());
        positions.push_back(p);
        pointRows.push_back(int32_t(i));
    }
    for (bool copy : {false, true})
        for (size_t f = 0; f < g.primCount(); ++f) {
            const auto p = g.prim(f);
            // Una cara tumbada en el plano quedaría dentro del objeto.
            if (std::all_of(p.begin(), p.end(), [&](int32_t v) { return twin[size_t(v)] == v; })) continue;
            if (copy)
                for (size_t k = p.size(); k-- > 0;) vertices.push_back(twin[size_t(p[k])]);
            else
                vertices.insert(vertices.end(), p.begin(), p.end());
            starts.push_back(int32_t(vertices.size()));
            primRows.push_back(int32_t(f));
        }
    Geometry out;
    out.points = g.points.gather(pointRows);
    out.editPositions() = std::move(positions);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(primRows);
    out.detail = g.detail;
    // El reflejo de una pieza es otra pieza, salvo que las dos se toquen en el plano.
    if (piece && !piece->empty()) {
        const auto free = uint32_t(*std::max_element(piece->begin(), piece->end())) + 1;
        const auto renumber = [&](std::vector<int32_t>& ids, size_t from) {
            for (size_t i = from; i < ids.size(); ++i)
                if (!joined.contains(ids[i])) ids[i] = int32_t(uint32_t(ids[i]) + free);
        };
        renumber(out.points.edit<int32_t>(attr::piece), g.pointCount());
        if (out.prims.find<int32_t>(attr::piece)) renumber(out.prims.edit<int32_t>(attr::piece), out.primCount() / 2);
    }
    separateCurves(out, g.pointCount());
    return out;
}

// --- Suavizar ---------------------------------------------------------------

Geometry smooth(CookContext& c) {
    Geometry g = c.input(0);
    const int steps = c.getInt("steps");
    const auto strength = float(c.getFloat("strength"));
    std::set<uint64_t> sides;
    for (size_t f = 0; f < g.primCount(); ++f) {
        const auto p = g.prim(f);
        for (size_t k = 0; k < p.size(); ++k) sides.insert(directed(p[k], p[(k + 1) % p.size()]));
    }
    std::vector<std::vector<int32_t>> beside(g.pointCount());
    std::vector<uint8_t> fixed(g.pointCount(), 0);
    for (uint64_t s : sides) {
        const auto a = int32_t(s >> 32), b = int32_t(uint32_t(s));
        const bool twoWay = sides.contains(directed(b, a));
        if (!twoWay && c.getBool("keep_border")) fixed[size_t(a)] = fixed[size_t(b)] = 1;
        if (twoWay && a > b) continue;
        beside[size_t(a)].push_back(b);
        beside[size_t(b)].push_back(a);
    }
    const std::vector<float> mask = maskOf(c, g);
    auto& points = g.editPositions();
    std::vector<Vec3> next(points.size());
    const auto pass = [&](float amount) {
        parallelFor(points.size(), 2048, [&](size_t i) {
            next[i] = points[i];
            if (beside[i].empty() || fixed[i]) return;
            Vec3 mean = Vec3::Zero();
            for (int32_t v : beside[i]) mean += points[size_t(v)] / float(beside[i].size());
            next[i] += (mask.empty() ? amount : amount * mask[i]) * (mean - points[i]);
        });
        points.swap(next);
    };
    for (int s = 0; s < steps; ++s) {
        c.checkCancelled();
        // El segundo paso, hacia fuera, devuelve el volumen que quita el primero (Taubin).
        pass(strength);
        if (c.getBool("keep_volume")) pass(-strength / (1 - 0.1f * strength));
    }
    return g;
}

// --- Remallar ---------------------------------------------------------------

Geometry remesh(CookContext& c) {
    const Geometry& g = c.input(0);
    if (g.pointCount() == 0) return g;
    const bool loose = g.primCount() == 0;
    const auto* size = g.points.find<float>(attr::size);
    const float extra = float(c.getFloat("thickness")) / 2;
    float biggest = 0;
    if (loose && size) biggest = std::max(0.f, *std::max_element(size->begin(), size->end())) / 2;
    TriMesh mesh = triangulate(g);
    const bool solid = !loose && isClosed(mesh.tris);
    if (!solid && extra <= 0 && biggest <= 0)
        throw CookError("La superficie está abierta. Dale grosor, o cierra antes sus huecos");
    const Bounds box = g.bounds();
    const float h = std::max((box.size().maxCoeff() + 2 * (std::max(extra, 0.f) + biggest)) / float(c.getInt("resolution")), 1e-6f);
    const Vec3 origin = box.min - Vec3::Constant(std::max(extra, 0.f) + biggest + 2 * h);
    const Vec3 span = (box.max + Vec3::Constant(std::max(extra, 0.f) + biggest + 2 * h) - origin) / h;
    fluid::Field field(int(std::ceil(span.x())) + 1, int(std::ceil(span.y())) + 1, int(std::ceil(span.z())) + 1);

    const Nearest nearest(g);
    const std::optional<InsideTester> inside = solid ? std::optional<InsideTester>(std::move(mesh)) : std::nullopt;
    parallelFor(size_t(field.nz), 1, [&](size_t k) {
        c.checkCancelled();
        for (int j = 0; j < field.ny; ++j)
            for (int i = 0; i < field.nx; ++i) {
                const Vec3 p = origin + Vec3(float(i), float(j), float(k)) * h;
                float d;
                if (loose) {
                    // Entre partículas que se tocan, la superficie las funde.
                    d = std::numeric_limits<float>::max();
                    float sum = 0;
                    for (int32_t v : nearest.pointsWithin(p, 2 * (biggest + extra) + h)) {
                        const float r = (size ? (*size)[size_t(v)] / 2 : 0) + extra;
                        const float away = (g.positions()[size_t(v)] - p).norm() - r;
                        d = std::min(d, away);
                        if (r > 0) sum += std::exp(-4 * away / r);
                    }
                    if (sum > 0) d = std::min(d, -std::log(sum) * (biggest + extra) / 4);
                    d = std::min(d, 2 * h);
                } else {
                    d = (nearest.surface(p).position - p).norm();
                    if (inside && inside->contains(p.cast<double>())) d = -std::max(d, 0.02f * h);
                    d -= extra;
                }
                field(i, j, int(k)) = d;
            }
    });
    Geometry out = fluid::surfaceOf(field, origin, h);
    if (!loose && out.primCount() > 0) {
        // Cada cara nueva hereda el material y demás de la más cercana.
        std::vector<int32_t> rows(out.primCount());
        parallelFor(rows.size(), 256, [&](size_t f) {
            Vec3 p = Vec3::Zero();
            for (int32_t v : out.prim(f)) p += out.positions()[size_t(v)] / float(out.prim(f).size());
            rows[f] = nearest.surface(p).prim;
        });
        if (const auto* rest = g.points.find<Vec3>(attr::rest)) {
            // Cada punto recuerda de qué lugar de la superficie original viene: ahí está su imagen.
            std::vector<Vec3> origins(out.pointCount());
            parallelFor(origins.size(), 256, [&](size_t i) {
                const Nearest::Surface s = nearest.surface(out.positions()[i]);
                origins[i].setZero();
                for (size_t k = 0; k < 3; ++k) origins[i] += (*rest)[size_t(s.points[k])] * s.weights[Eigen::Index(k)];
            });
            out.points.edit<Vec3>(attr::rest) = std::move(origins);
        }
        out.prims = g.prims.gather(rows);
        out.prims.remove(attr::piece);
    }
    out.detail = g.detail;
    return out;
}

ParamSpec axisParam(std::string label) {
    return ParamSpec::choice("axis", std::move(label), {{"y", "Y (vertical)"}, {"x", "X"}, {"z", "Z"}});
}

}  // namespace

void registerModeling(Registry& registry) {
    registry.add({.id = "extrude", .label = "Extruir", .category = category::modify,
                  .description = "Saca las caras hacia fuera, o da grosor a una superficie abierta.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::real("distance", "Distancia", 0.2, -2, 2),
                             ParamSpec::choice("mode", "Modo", {{"faces", "Cada cara por separado"}, {"together", "Todas juntas"}}),
                             ParamSpec::real("inset", "Encoger la cara", 0, 0, 1).limits(-10, 1).tip("Solo cara por cara."),
                             ParamSpec::text("faces", "Solo las caras que cumplan", "")
                                 .tip("Vacío: todas. Ejemplos: @N.y > 0.5 o rand(@primnum) < 0.3")},
                  .cook = extrude,
                  .usesTime = [](const ParamMap& p) { return expression::usesTime(std::get<std::string>(p.at("faces"))); }});
    registry.add({.id = "deform", .label = "Doblar y retorcer", .category = category::modify,
                  .description = "Dobla, retuerce o afila un objeto a lo largo de un eje.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::choice("type", "Tipo", {{"bend", "Doblar"}, {"twist", "Retorcer"}, {"taper", "Afilar"}}),
                             axisParam("A lo largo de"),
                             ParamSpec::real("angle", "Ángulo (grados)", 45, -360, 360),
                             ParamSpec::real("factor", "Tamaño del final al afilar", 0.5, 0, 2).limits(0, 1000)},
                  .cook = deform});
    registry.add({.id = "delete", .label = "Borrar", .category = category::modify,
                  .description = "Quita caras o puntos por condición, por zona o al azar.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::choice("how", "Elegir", {{"condition", "Por condición"}, {"box", "Dentro de una caja"},
                                                               {"sphere", "Dentro de una esfera"}, {"random", "Al azar"}}),
                             ParamSpec::choice("what", "Borrar", {{"prims", "Caras"}, {"points", "Puntos"}}),
                             ParamSpec::text("condition", "Condición", "@P.y < 0").tip("Ejemplos: @N.y > 0.5 o @piece == 3"),
                             ParamSpec::vector("center", "Centro de la zona", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::vector("size", "Tamaño de la zona", Vec3(1, 1, 1), 0, 10).limits(0, 1e6),
                             ParamSpec::real("amount", "Parte al azar", 0.5, 0, 1).limits(0, 1),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9),
                             ParamSpec::boolean("invert", "Borrar el resto", false)},
                  .cook = erase,
                  .usesTime = [](const ParamMap& p) { return std::get<std::string>(p.at("how")) == "condition" &&
                                                             expression::usesTime(std::get<std::string>(p.at("condition"))); }});
    registry.add({.id = "repeat", .label = "Repetir", .category = category::create,
                  .description = "Hace copias en fila, en círculo o en espiral: cada una parte de la anterior.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::integer("count", "Copias", 5, 1, 50).limits(1, 100000),
                             ParamSpec::vector("translate", "Mover cada vez", Vec3(1.5f, 0, 0), -5, 5),
                             ParamSpec::vector("rotate", "Girar cada vez (grados)", Vec3(0, 0, 0), -180, 180),
                             ParamSpec::real("scale", "Escalar cada vez", 1, 0.5, 1.5).limits(0.001, 1000)},
                  .cook = repeat});
    registry.add({.id = "mirror", .label = "Reflejar", .category = category::modify,
                  .description = "Añade la mitad simétrica y la une por el plano del espejo.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::choice("axis", "Eje", {{"x", "X"}, {"y", "Y (vertical)"}, {"z", "Z"}}),
                             ParamSpec::real("position", "Posición del espejo", 0, -5, 5)},
                  .cook = mirror});
    registry.add({.id = "weld", .label = "Soldar puntos", .category = category::modify,
                  .description = "Une los puntos que casi coinciden. Cierra muchas mallas importadas.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::real("distance", "Distancia", 0.001, 0, 0.1).limits(0, 1e4)},
                  .cook = [](CookContext& c) { return welded(c.input(0), float(c.getFloat("distance"))); }});
    registry.add({.id = "smooth", .label = "Suavizar", .category = category::modify,
                  .description = "Alisa las irregularidades sin añadir caras.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::integer("steps", "Pasadas", 10, 0, 100).limits(0, 10000),
                             ParamSpec::real("strength", "Fuerza", 0.5, 0, 1).limits(0, 1),
                             ParamSpec::boolean("keep_volume", "Conservar el volumen", true),
                             ParamSpec::boolean("keep_border", "No mover los bordes", true), maskedParam()},
                  .cook = smooth});
    registry.add({.id = "remesh", .label = "Remallar", .category = category::modify,
                  .description = "Rehace la malla con caras del mismo tamaño y la deja cerrada. Funde objetos que se cruzan, "
                                 "da grosor a superficies y convierte partículas en una masa.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::integer("resolution", "Detalle", 60, 10, 200).limits(4, 512)
                                 .tip("Celdas en el lado más largo. El doble tarda unas ocho veces más."),
                             ParamSpec::real("thickness", "Grosor añadido", 0, 0, 1).limits(-1e4, 1e4)},
                  .cook = remesh});
}

}  // namespace ff::nodes
