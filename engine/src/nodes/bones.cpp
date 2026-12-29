// Huesos: una curva es una cadena de articulaciones. Se gira o se lleva a un
// lugar, y la malla la sigue.
#include "ff/paint.h"
#include "ff/texture.h"
#include "nodes/nodes.h"
#include "parallel.h"

#include <Eigen/Geometry>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace ff::nodes {
namespace {

using Quat = Eigen::Quaternionf;

/// Vec3 por punto: giro acumulado del hueso que llega a él, como eje por ángulo.
constexpr std::string_view kTurn = "turn";

struct Chain {
    size_t first, count;
};

std::vector<Chain> chainsOf(const Geometry& g) {
    const auto* id = g.points.find<int32_t>(attr::curve);
    if (!id) throw CookError("Los huesos son curvas. Conecta un nodo «Curva»");
    std::vector<Chain> out;
    for (size_t i = 0; i < g.pointCount();) {
        size_t j = i;
        while (j < g.pointCount() && (*id)[j] == (*id)[i]) ++j;
        if (j - i >= 2 && (*id)[i] >= 0) out.push_back({i, j - i});
        i = j;
    }
    if (out.empty()) throw CookError("No hay ninguna cadena de huesos: hace falta una curva de dos puntos o más");
    return out;
}

const Chain& chosen(const CookContext& c, const std::vector<Chain>& chains) {
    const auto i = size_t(c.getInt("chain") - 1);
    if (i >= chains.size()) throw CookError("Solo hay " + std::to_string(chains.size()) + (chains.size() == 1 ? " cadena" : " cadenas") + " de huesos");
    return chains[i];
}

Quat fromVector(const Vec3& v) {
    const float angle = v.norm();
    return angle > 1e-8f && std::isfinite(angle) ? Quat(Eigen::AngleAxisf(angle, v / angle)) : Quat::Identity();
}
Vec3 toVector(const Quat& q) {
    const Eigen::AngleAxisf a(q.normalized());
    return a.axis() * a.angle();
}

/// Mueve una cadena a sus lugares nuevos y arrastra las que cuelgan de ella.
/// `turns` es cuánto gira cada punto, con el hueso que llega a él.
void moveChain(Geometry& g, const std::vector<Chain>& chains, const Chain& chain, const std::vector<Vec3>& places, const std::vector<Quat>& turns) {
    const std::vector<Vec3> before = g.positions();
    auto& points = g.editPositions();
    auto& turn = g.points.edit<Vec3>(kTurn);
    const float close = 1e-4f * std::max(g.bounds().diagonal(), 1e-6f);
    const auto apply = [&](size_t i, const Vec3& place, const Quat& by) {
        points[i] = place;
        turn[i] = toVector(by * fromVector(turn[i]));
    };
    std::vector<uint8_t> moved(chains.size(), 0);
    std::vector<std::pair<size_t, Quat>> pending;
    // Una cadena cuelga del punto en el que empieza, y gira con él.
    const auto hang = [&](size_t joint, const Quat& by) {
        for (size_t k = 0; k < chains.size(); ++k) {
            if (moved[k] || (before[chains[k].first] - before[joint]).norm() > close) continue;
            moved[k] = 1;
            for (size_t i = chains[k].first; i < chains[k].first + chains[k].count; ++i)
                apply(i, points[joint] + by * (before[i] - before[joint]), by);
            pending.emplace_back(k, by);
        }
    };
    for (size_t k = 0; k < chains.size(); ++k) moved[k] = chains[k].first == chain.first;
    for (size_t k = 0; k < chain.count; ++k) apply(chain.first + k, places[k], turns[k]);
    // Del primer punto no cuelga nadie: es de donde parte la cadena.
    for (size_t k = 1; k < chain.count; ++k) hang(chain.first + k, turns[k]);
    while (!pending.empty()) {
        const auto [k, by] = pending.back();
        pending.pop_back();
        for (size_t i = 1; i < chains[k].count; ++i) hang(chains[k].first + i, by);
    }
}

Geometry rotateBone(CookContext& c) {
    Geometry g = c.input(0);
    const auto chains = chainsOf(g);
    const Chain& chain = chosen(c, chains);
    const auto joint = size_t(c.getInt("joint") - 1);
    if (joint + 1 >= chain.count)
        throw CookError("Esta cadena tiene " + std::to_string(chain.count - 1) + (chain.count == 2 ? " hueso" : " huesos") + ": elige uno de ellos");
    const Vec3 angles = c.getVec3("angles") * float(kPi / 180);
    const Quat turn = Quat(Eigen::AngleAxisf(angles.y(), Vec3::UnitY())) * Quat(Eigen::AngleAxisf(angles.x(), Vec3::UnitX())) *
                      Quat(Eigen::AngleAxisf(angles.z(), Vec3::UnitZ()));
    // Los ejes giran con el hueso anterior: doblar la rodilla es igual con la pierna levantada.
    const auto* before = g.points.find<Vec3>(kTurn);
    const Quat parent = before && joint > 0 ? fromVector((*before)[chain.first + joint]) : Quat::Identity();
    const Quat by = parent * turn * parent.conjugate();
    const Vec3 pivot = g.positions()[chain.first + joint];
    std::vector<Vec3> places;
    std::vector<Quat> turns;
    for (size_t k = 0; k < chain.count; ++k) {
        const Vec3& p = g.positions()[chain.first + k];
        places.push_back(k <= joint ? p : Vec3(pivot + by * (p - pivot)));
        turns.push_back(k <= joint ? Quat::Identity() : by);
    }
    moveChain(g, chains, chain, places, turns);
    return g;
}

Geometry reach(CookContext& c) {
    Geometry g = c.input(0);
    const auto chains = chainsOf(g);
    const Chain& chain = chosen(c, chains);
    const Vec3 target = c.getVec3("target"), pole = c.getVec3("bend");
    const auto first = g.positions().begin() + std::ptrdiff_t(chain.first);
    const std::vector<Vec3> start(first, first + std::ptrdiff_t(chain.count));
    std::vector<Vec3> p = start;
    std::vector<float> length;
    float total = 0;
    for (size_t k = 0; k + 1 < p.size(); ++k) total += length.emplace_back((p[k + 1] - p[k]).norm());
    if (!(total > 0)) throw CookError("Los huesos de esta cadena no tienen longitud");
    const Vec3 root = p[0], line = target - root;
    const Vec3 axis = line.norm() > 1e-6f * total ? Vec3(line.normalized()) : Vec3((p[1] - p[0]).normalized());
    if (line.norm() >= total) {
        // No llega: se estira hacia él.
        for (size_t k = 0; k + 1 < p.size(); ++k) p[k + 1] = p[k] + axis * length[k];
        c.warn("El destino está más lejos de lo que alcanzan los huesos");
    } else if (p.size() > 2) {
        // Se parte de una cadena un poco doblada hacia donde se pide: recta no sabría hacia dónde doblarse.
        Vec3 side = pole - root;
        side -= axis * axis.dot(side);
        if (side.norm() < 1e-4f * total)
            for (const Vec3& q : start) side += (q - root) - axis * axis.dot(q - root);
        if (side.norm() < 1e-4f * total) side = axis.unitOrthogonal();
        side.normalize();
        float along = 0;
        for (size_t k = 1; k < p.size(); ++k) {
            along += length[k - 1];
            const float t = along / total;
            p[k] = root + axis * line.norm() * t + side * total * 0.5f * std::sin(float(kPi) * t);
        }
        // Se recorre la cadena hacia atrás y hacia delante hasta que llega (FABRIK).
        for (int turn = 0; turn < 200 && ((p.back() - target).norm() > 1e-5f * total || turn < 2); ++turn) {
            const auto toward = [](const Vec3& from, const Vec3& to, float size) {
                const Vec3 d = to - from;
                const float n = d.norm();
                return Vec3(from + (n > 1e-12f ? Vec3(d / n) : Vec3(Vec3::UnitY())) * size);
            };
            p.back() = target;
            for (size_t k = p.size() - 1; k-- > 0;) p[k] = toward(p[k + 1], p[k], length[k]);
            p[0] = root;
            for (size_t k = 0; k + 1 < p.size(); ++k) p[k + 1] = toward(p[k], p[k + 1], length[k]);
        }
    } else {
        p[1] = root + axis * length[0];
    }
    const auto mix = float(c.getFloat("mix"));
    std::vector<Quat> turns{Quat::Identity()};
    for (size_t k = 0; k + 1 < p.size(); ++k) {
        const Quat full = Quat::FromTwoVectors(start[k + 1] - start[k], p[k + 1] - p[k]);
        turns.push_back(length[k] > 0 ? Quat::Identity().slerp(mix, full) : Quat::Identity());
    }
    for (size_t k = 0; k + 1 < p.size(); ++k) p[k + 1] = p[k] + turns[k + 1] * (start[k + 1] - start[k]);
    moveChain(g, chains, chain, p, turns);
    return g;
}

/// Giro y desplazamiento en un solo valor que se puede mezclar sin que las
/// articulaciones se estrangulen (cuaternión dual).
struct Motion {
    Eigen::Vector4f turn = Eigen::Vector4f::Zero(), move = Eigen::Vector4f::Zero();
};

Geometry deform(CookContext& c) {
    Geometry g = c.input(0);
    const Geometry &rest = c.input(1), &posed = c.input(2);
    const auto chains = chainsOf(rest);
    if (posed.pointCount() != rest.pointCount()) throw CookError("Los huesos en reposo y los movidos deben ser los mismos");
    const auto *turn0 = rest.points.find<Vec3>(kTurn), *turn1 = posed.points.find<Vec3>(kTurn);
    struct Bone {
        Vec3 a, side;
        float length2;
        Motion motion;
        const std::vector<float>* painted;  ///< Cuánto sigue cada punto solo a este hueso, si se ha pintado.
    };
    std::vector<Bone> bones;
    int number = 0;
    for (const Chain& chain : chains)
        for (size_t i = chain.first; i + 1 < chain.first + chain.count; ++i) {
            ++number;
            const Vec3 a = rest.positions()[i], b = rest.positions()[i + 1], a1 = posed.positions()[i], b1 = posed.positions()[i + 1];
            if ((b - a).squaredNorm() < 1e-16f) continue;
            Quat q = (turn1 ? fromVector((*turn1)[i + 1]) : Quat::Identity()) * (turn0 ? fromVector((*turn0)[i + 1]).conjugate() : Quat::Identity());
            // Si los huesos se han movido con otros nodos, el giro sale de hacia dónde apuntan.
            if ((b1 - a1).squaredNorm() > 1e-16f) q = Quat::FromTwoVectors(q * (b - a), b1 - a1) * q;
            q.normalize();
            const Vec3 t = a1 - q * a;
            Quat half = Quat(0, t.x() / 2, t.y() / 2, t.z() / 2) * q;
            bones.push_back({a, b - a, (b - a).squaredNorm(), {q.coeffs(), half.coeffs()}, c.input(0).points.find<float>(boneAttribute(number))});
        }
    if (bones.empty()) throw CookError("Los huesos no tienen longitud");
    const bool anyPainted = std::any_of(bones.begin(), bones.end(), [](const Bone& b) { return b.painted; });
    // Las columnas siguen vivas aunque la malla cambie: son de la entrada.
    keepRest(g);
    // De muy suave a muy marcado.
    const float power = 2 + 10 * (1 - float(c.getFloat("softness")));
    auto& points = g.editPositions();
    parallelFor(points.size(), 256, [&](size_t i) {
        const Vec3 p = points[i];
        // Los cuatro huesos más cercanos.
        std::array<std::pair<float, size_t>, 4> best;
        best.fill({std::numeric_limits<float>::infinity(), 0});
        for (size_t b = 0; b < bones.size(); ++b) {
            const Bone& bone = bones[b];
            const float t = std::clamp((p - bone.a).dot(bone.side) / bone.length2, 0.f, 1.f), d = (p - bone.a - bone.side * t).squaredNorm();
            if (!(d < best[3].first)) continue;
            best[3] = {d, b};
            for (size_t k = 3; k > 0 && best[k].first < best[k - 1].first; --k) std::swap(best[k], best[k - 1]);
        }
        if (!std::isfinite(best[0].first)) return;
        Motion sum;
        // Lo pintado manda; el reparto automático se queda con lo que falte hasta 1.
        float painted = 0;
        Motion fixed;
        const Eigen::Vector4f& side = bones[best[0].second].motion.turn;
        if (anyPainted)
            for (const Bone& b : bones) {
                const float v = b.painted ? (*b.painted)[i] : 0;
                if (!(v > 0) || !std::isfinite(v)) continue;
                painted += v;
                const float w = b.motion.turn.dot(side) < 0 ? -v : v;
                fixed.turn += b.motion.turn * w;
                fixed.move += b.motion.move * w;
            }
        float total = 0;
        const float nearest = std::max(best[0].first, 1e-12f * bones[best[0].second].length2);
        for (const auto& [d, b] : best) {
            if (!std::isfinite(d)) continue;
            // Relativo al más cercano para no salirse de los números posibles.
            const float w = std::pow(nearest / std::max(d, nearest), power / 2);
            const Motion& m = bones[b].motion;
            total += w;
            const float sign = m.turn.dot(bones[best[0].second].motion.turn) < 0 ? -w : w;
            sum.turn += m.turn * sign;
            sum.move += m.move * sign;
        }
        if (painted > 0) {
            const float remaining = std::max(1 - painted, 0.f) / total;
            sum.turn = sum.turn * remaining + fixed.turn;
            sum.move = sum.move * remaining + fixed.move;
        }
        const float n = sum.turn.norm();
        if (!(n > 1e-6f)) return;
        const Quat q(Eigen::Vector4f(sum.turn / n)), h(Eigen::Vector4f(sum.move / n));
        points[i] = q * p + 2 * (h * q.conjugate()).vec();
    });
    return g;
}

ParamSpec chainParam() {
    return ParamSpec::integer("chain", "Cadena", 1, 1, 10).limits(1, 1'000'000).tip("Si has unido varias curvas, cuál de ellas. Las que empiezan en un punto de otra se mueven con ella.");
}

}  // namespace

void registerBones(Registry& registry) {
    registry.add({.id = "bone_rotate", .label = "Girar hueso", .category = category::modify,
                  .description = "Gira un hueso de una cadena y todo lo que va detrás. Los huesos son las rectas entre los puntos de una curva; dibújala «Por puntos» y sin «Recorrido suave».",
                  .inputs = {{"Huesos"}},
                  .params = {chainParam(), ParamSpec::integer("joint", "Hueso", 1, 1, 10).limits(1, 1'000'000).tip("El 1 es el primero de la curva."),
                             ParamSpec::vector("angles", "Giro (grados)", Vec3(0, 0, 0), -180, 180)},
                  .cook = rotateBone});
    registry.add({.id = "bone_reach", .label = "Llevar huesos a un lugar", .category = category::modify,
                  .description = "Dobla una cadena de huesos para que su punta llegue a un lugar, como una mano que coge algo o un pie que pisa (cinemática inversa).",
                  .inputs = {{"Huesos"}},
                  .params = {chainParam(), ParamSpec::vector("target", "Destino", Vec3(1, 1, 0), -5, 5),
                             ParamSpec::vector("bend", "El codo mira hacia", Vec3(0, 0, 0), -5, 5).tip("Un lugar hacia el que se dobla la cadena."),
                             ParamSpec::real("mix", "Mezcla", 1, 0, 1).limits(0, 1).tip("0 deja los huesos como estaban.")},
                  .cook = reach});
    registry.add({.id = "bone_deform", .label = "Mover con huesos", .category = category::modify,
                  .description = "La malla sigue a los huesos: cada parte se mueve con los más cercanos. Para decidir tú qué parte sigue a un hueso, píntala antes con «Pintar».",
                  .inputs = {{"Malla"}, {"Huesos en reposo"}, {"Huesos movidos"}},
                  .params = {ParamSpec::real("softness", "Suavidad de las articulaciones", 0.5, 0, 1).limits(0, 1)},
                  .cook = deform});
}

}  // namespace ff::nodes
