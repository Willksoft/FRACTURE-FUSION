#include "people/body.h"

#include "ff/bvh.h"
#include "ff/look.h"
#include "ff/texture.h"
#include "parallel.h"
#include "random.h"

#include <map>
#include <algorithm>
#include <cmath>
#include <list>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace ff::people {
namespace {

float mix(float a, float b, float t) { return a + (b - a) * t; }
Vec3 mix(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

struct Outfit {
    const char *id, *label;
    std::vector<const char*> woman, man;
};

const std::vector<Outfit>& outfits() {
    static const std::vector<Outfit> list{
        {"tshirt", "Camiseta y vaqueros", {"tee_f", "jeans_f", "trainers"}, {"tee_m", "trainers"}},
        {"shirt", "Camisa y vaqueros", {"shirt_m", "shoes_brown"}, {"shirt_m", "shoes_brown"}},
        {"sweater", "Jersey y vaqueros", {"sweater", "jeans_f", "shoes_brown"}, {"sweater", "jeans_m", "shoes_brown"}},
        {"jacket", "Chaqueta y vaqueros", {"jacket", "shoes_brown"}, {"jacket", "shoes_brown"}},
        {"suit", "Traje", {"suit_f", "shoes_black"}, {"suit_m", "shoes_black"}},
        {"skirt", "Blusa y falda", {"blouse", "shoes_black"}, {"blouse", "shoes_black"}},
        {"long_skirt", "Camiseta y falda larga", {"tucked", "skirt", "shoes_brown"}, {"tucked", "skirt", "shoes_brown"}},
        {"sport", "Deporte", {"sport_f", "trainers"}, {"tee_m", "trainers"}},
        {"overalls", "Peto de trabajo", {"overalls", "shoes_brown"}, {"overalls", "shoes_brown"}},
        {"robe", "Túnica", {"robe", "hood", "shoes_brown"}, {"robe", "hood", "shoes_brown"}},
    };
    return list;
}

/// Peso de cada edad de las que hay modelo: 1, 10, 25 y 90 años.
std::array<float, 4> ages(double age) {
    const auto part = [&](double from, double to) { return float(std::clamp((age - from) / (to - from), 0.0, 1.0)); };
    const float child = part(1, 10), young = part(10, 25), old = part(25, 90);
    return {1 - child, child - young, young - old, old};
}
constexpr const char* kAges[4] = {"baby", "child", "young", "old"};

/// Suma formas a los puntos del cuerpo.
class Clay {
public:
    explicit Clay(const Library& library) : library_(library), points_(library.base) {}

    void add(const std::string& name, float amount) {
        if (std::abs(amount) < 1e-4f || !library_.hasShape(name)) return;
        const auto s = library_.shape(name);
        if (s->at.empty())
            for (size_t i = 0; i < points_.size(); ++i) points_[i] += s->move[i] * amount;
        else
            for (size_t i = 0; i < s->at.size(); ++i) points_[size_t(s->at[i])] += s->move[i] * amount;
    }
    /// Rasgo con dos extremos: negativo hacia el primero y positivo hacia el segundo.
    void trait(const std::string& name, float amount) { add(name + (amount < 0 ? "-" : "+"), std::abs(amount)); }

    float tall() const {
        float low = 1e9f, high = -1e9f;
        for (size_t i = 0; i < library_.bodyPoints; ++i) low = std::min(low, points_[i].y()), high = std::max(high, points_[i].y());
        return high - low;
    }
    std::vector<Vec3>& points() { return points_; }

private:
    const Library& library_;
    std::vector<Vec3> points_;
};

/// Cuánto puede variar cada rasgo de una persona a otra.
float reach(const std::string& trait) {
    if (trait.starts_with("measure") || trait.starts_with("torso") || trait.starts_with("stomach") || trait.starts_with("buttocks")) return 0.3f;
    if (trait.starts_with("ear-shape") || trait.starts_with("neck") || trait.starts_with("chin-cleft") || trait.starts_with("nose-septum")) return 0.3f;
    if (trait.starts_with("eye-scale") || trait.starts_with("eye-trans") || trait.starts_with("head-scale") || trait.starts_with("nose-hump")) return 0.35f;
    if (trait.starts_with("eye-push") || trait.starts_with("eye-bag") || trait.starts_with("mouth-trans")) return 0.3f;
    return 0.5f;
}

std::vector<Vec3> sculpted(const Library& library, const Looks& l) {
    Clay clay(library);
    const std::string sex = l.female ? "female" : "male";
    const auto age = ages(l.age);
    Random dice(uint64_t(uint32_t(l.seed)), 77);
    const auto unit = [&] { return float(dice.unit()); };
    // Casi todos cerca del centro y pocos en los extremos.
    const auto bell = [&] { return (unit() + unit() + unit()) / 1.5f - 1; };

    const auto three = [](double v) {
        const float x = float(std::clamp(v, 0.0, 1.0)) * 2 - 1;
        return std::array<float, 3>{std::max(-x, 0.f), 1 - std::abs(x), std::max(x, 0.f)};
    };
    const auto muscle = three(l.muscle), weight = three(l.weight);
    constexpr const char* kLevels[3] = {"min", "average", "max"};
    std::array<float, 3> origin{};
    {
        const float a = unit(), b = unit(), c = unit();  // se piden siempre, para que la cara no dependa de la ascendencia
        if (l.ancestry == "african") origin = {1, 0, 0};
        else if (l.ancestry == "asian") origin = {0, 1, 0};
        else if (l.ancestry == "caucasian") origin = {0, 0, 1};
        else origin = {a / (a + b + c + 1e-6f), b / (a + b + c + 1e-6f), c / (a + b + c + 1e-6f)};
    }
    constexpr const char* kOrigins[3] = {"african", "asian", "caucasian"};
    for (size_t a = 0; a < 4; ++a) {
        for (size_t m = 0; m < 3; ++m)
            for (size_t w = 0; w < 3; ++w)
                clay.add("universal-" + sex + "-" + kAges[a] + "-" + kLevels[m] + "muscle-" + kLevels[w] + "weight", age[a] * muscle[m] * weight[w]);
        for (size_t o = 0; o < 3; ++o) clay.add(std::string(kOrigins[o]) + "-" + sex + "-" + kAges[a], age[a] * origin[o]);
    }

    // Rasgos propios. En los niños están menos marcados.
    const float marked = float(std::clamp(0.45 + (l.age - 5) * 0.035, 0.45, 1.0));
    for (const std::string& name : library.traits) clay.trait(name, bell() * reach(name) * marked);
    for (const std::string& name : library.heads) clay.add("head-" + name, std::max(0.f, unit() - 0.6f) * 0.8f * marked);
    for (const std::string& name : library.asymmetry) clay.trait(name, bell() * 0.35f);
    const float cup = bell() * 0.9f;
    if (l.female && l.age > 13) clay.add(std::string("cup-young-") + (cup < 0 ? "mincup" : "maxcup"), std::abs(cup) * float(std::min(1.0, (l.age - 13) / 5)) * (1 - age[3]));

    // Altura: hasta cierto punto cambian las proporciones, y el resto es escala.
    const float spread = bell() * 0.05f;
    const float wanted = l.height > 0 ? float(l.height) : float(usualHeight(l.female, l.age)) * (1 + spread);
    const float now = clay.tall();
    const bool taller = wanted > now;
    Clay longer = clay;
    for (size_t a = 0; a < 4; ++a) longer.add(sex + "-" + kAges[a] + "-averagemuscle-averageweight-" + (taller ? "max" : "min") + "height", age[a]);
    const float change = longer.tall() - now;
    const float part = std::abs(change) > 1e-3f ? std::clamp((wanted - now) / change, 0.f, 0.55f) : 0.f;
    std::vector<Vec3> out = std::move(clay.points());
    for (size_t i = 0; i < out.size(); ++i) out[i] += (longer.points()[i] - out[i]) * part;
    float low = 1e9f, high = -1e9f;
    for (size_t i = 0; i < library.bodyPoints; ++i) low = std::min(low, out[i].y()), high = std::max(high, out[i].y());
    const float scale = wanted / std::max(high - low, 1e-3f);
    for (Vec3& p : out) p *= scale;
    return out;
}

/// Lleva una pieza al cuerpo: cada punto sigue a tres del cuerpo, a una distancia proporcional a su talla.
/// Interior de la boca que queda detrás del labio de abajo y de la barbilla. La piel se
/// mueve más que él: al sonreír retrocede y, si no se cuida, lo deja asomar.
std::vector<Body::Covered> coveredBy(const Body& body) {
    const Library& library = Library::shared();
    const Vec3 low = body.heads[size_t(library.bone("oris01"))], up = body.heads[size_t(library.bone("oris05"))];
    const auto& points = body.rest.positions();
    const auto& starts = body.rest.primStarts();
    const auto& corners = body.rest.vertices();
    const float side = 0.025f, top = mix(low.y(), up.y(), 0.6f), bottom = low.y() - 0.02f, back = low.z() - 0.03f;
    const auto around = [&](const Vec3& p, float more) { return std::abs(p.x() - low.x()) < side + more && p.y() < top + more && p.y() > bottom - more && p.z() > back - more; };
    std::vector<std::array<int, 3>> skin;
    for (size_t f = 0; f + 1 < starts.size(); ++f) {
        if (!around(points[size_t(corners[size_t(starts[f])])], 0.01f)) continue;
        for (int32_t c = starts[f] + 1; c + 1 < starts[f + 1]; ++c) skin.push_back({corners[size_t(starts[f])], corners[size_t(c)], corners[size_t(c) + 1]});
    }
    const Bvh tree(points, skin);
    std::vector<Body::Covered> out;
    for (size_t i = 0; i < points.size(); ++i) {
        const Vec3& p = points[i];
        if (!around(p, 0)) continue;
        const RayHit hit = tree.closest({p + Vec3(0, 0, 0.1f), -Vec3::UnitZ()});
        if (!hit || 0.1f - hit.t < 0.0004f) continue;
        out.push_back({int32_t(i), skin[size_t(hit.triangle)], Vec3(1 - hit.u - hit.v, hit.u, hit.v), std::min(0.1f - hit.t, 0.006f)});
    }
    return out;
}

std::vector<Vec3> fitted(const Part& part, const std::vector<Vec3>& body) {
    Vec3 scale = Vec3::Ones();
    for (int i = 0; i < 3; ++i) {
        const auto& s = part.scale[size_t(i)];
        if (s.reference > 0) scale[i] = std::abs(body[size_t(s.a)][i] - body[size_t(s.b)][i]) / s.reference;
    }
    std::vector<Vec3> out(part.refs.size());
    for (size_t i = 0; i < out.size(); ++i) {
        const auto& r = part.refs[i];
        out[i] = body[size_t(r[0])] * part.blend[i].x() + body[size_t(r[1])] * part.blend[i].y() + body[size_t(r[2])] * part.blend[i].z() + part.offset[i].cwiseProduct(scale);
    }
    return out;
}

/// Mete hacia dentro la piel que queda bajo la ropa, para que no asome al doblarse.
std::vector<Vec3> tuckedIn(const Library& library, const std::vector<Vec3>& body, const std::vector<std::shared_ptr<const Part>>& clothes, const std::vector<uint8_t>& neck) {
    std::vector<Vec3> normals(body.size(), Vec3::Zero());
    const Faces& faces = library.body;
    for (size_t f = 0; f + 1 < faces.starts.size(); ++f)
        for (int32_t k = faces.starts[f] + 1; k + 1 < faces.starts[f + 1]; ++k) {
            const int32_t a = faces.corners[size_t(faces.starts[f])], b = faces.corners[size_t(k)], c = faces.corners[size_t(k) + 1];
            const Vec3 n = (body[size_t(b)] - body[size_t(a)]).cross(body[size_t(c)] - body[size_t(a)]);
            for (int32_t v : {a, b, c}) normals[size_t(v)] += n;
        }
    std::vector<uint8_t> under(body.size(), 0);
    for (const auto& c : clothes)
        for (size_t i = 0; i < c->refs.size(); ++i)
            for (int j = 0; j < 3; ++j)
                if (c->blend[i][j] > 0.15f && !neck[size_t(c->refs[i][size_t(j)])]) under[size_t(c->refs[i][size_t(j)])] = 1;
    std::vector<Vec3> out = body;
    for (size_t i = 0; i < body.size(); ++i)
        if (under[i] && normals[i].squaredNorm() > 0) out[i] -= normals[i].normalized() * 0.006f;
    return out;
}

/// En una falda no hay dos perneras: reparte entre los dos lados los huesos que
/// la mueven, para que la tela quede tendida de una pierna a la otra.
Weights skirted(const Library& library, const Part& part, const std::vector<Vec3>& points, float hip, bool jacket) {
    const size_t count = points.size(), bones = library.bones.size();
    std::vector<std::vector<int32_t>> beside(count);
    for (size_t f = 0; f + 1 < part.faces.starts.size(); ++f) {
        const int32_t from = part.faces.starts[f], to = part.faces.starts[f + 1];
        for (int32_t k = from; k < to; ++k) {
            const int32_t a = part.faces.corners[size_t(k)], b = part.faces.corners[size_t(k + 1 < to ? k + 1 : from)];
            beside[size_t(a)].push_back(b);
            beside[size_t(b)].push_back(a);
        }
    }
    std::vector<float> now(count * bones, 0.f), next;
    for (size_t i = 0; i < count; ++i)
        for (int32_t k = part.weights.starts[i]; k < part.weights.starts[i + 1]; ++k) now[i * bones + part.weights.bones[size_t(k)]] = part.weights.amounts[size_t(k)];
    const bool brief = part.image == "blusa";
    // En la corta, de un costado al otro cada punto pasa poco a poco de seguir una pierna a seguir la otra.
    for (size_t l = 0; brief && l < bones; ++l) {
        const std::string& name = library.bones[l].name;
        if (!name.ends_with(".L") || !(name.starts_with("upperleg") || name.starts_with("lowerleg") || name.starts_with("foot"))) continue;
        const size_t r = size_t(library.bone(name.substr(0, name.size() - 1) + "R"));
        for (size_t i = 0; i < count; ++i) {
            const float both = now[i * bones + l] + now[i * bones + r], u = std::clamp(points[i].x() / 0.26f + 0.5f, 0.f, 1.f), left = u * u * (3 - 2 * u);
            now[i * bones + l] = both * left;
            now[i * bones + r] = both * (1 - left);
        }
    }
    std::vector<uint8_t> loose(count, !jacket);  // de un traje, solo el faldón de la chaqueta
    for (size_t f = 0; jacket && f + 1 < part.faces.starts.size(); ++f)
        if (!part.group.empty() && part.group[f] == 1)
            for (int32_t k = part.faces.starts[f]; k < part.faces.starts[f + 1]; ++k) loose[size_t(part.faces.corners[size_t(k)])] = 1;
    // Las largas caen casi rectas: la rodilla y el pie apenas las doblan.
    const int passes = jacket ? 25 : brief ? 8 : 45;
    for (int pass = 0; pass < passes; ++pass) {
        next = now;
        parallelFor(count, 256, [&](size_t i) {
            const float amount = std::clamp((hip - points[i].y()) / 0.08f, 0.f, 1.f);
            if (!loose[i] || amount <= 0 || beside[i].empty()) return;
            const float share = amount / float(beside[i].size());
            float* to = &next[i * bones];
            for (size_t b = 0; b < bones; ++b) to[b] *= 1 - amount;
            for (int32_t v : beside[i])
                for (size_t b = 0; b < bones; ++b) to[b] += share * now[size_t(v) * bones + b];
        });
        now.swap(next);
    }
    Weights out;
    out.starts.assign(1, 0);
    for (size_t i = 0; i < count; ++i) {
        float sum = 0;
        for (size_t b = 0; b < bones; ++b)
            if (now[i * bones + b] > 0.01f) sum += now[i * bones + b];
        for (size_t b = 0; b < bones; ++b)
            if (now[i * bones + b] > 0.01f) {
                out.bones.push_back(static_cast<decltype(out.bones)::value_type>(b));
                out.amounts.push_back(now[i * bones + b] / sum);
            }
        out.starts.push_back(int32_t(out.bones.size()));
    }
    return out;
}

/// Divide cada cara en cuatro y redondea lo añadido siguiendo la curva de la
/// superficie, para que las siluetas no enseñen las aristas.
struct Finer {
    std::vector<Vec3> points;
    Faces faces;
    Weights weights;
    std::vector<int32_t> from;  ///< Cara de la que sale cada una.
};

template <class Chosen>
Finer finer(const std::vector<Vec3>& points, const Faces& faces, const Weights& weights, const Chosen& chosen) {
    Finer out{points, {}, weights, {}};
    std::vector<Vec3> normals(points.size(), Vec3::Zero());
    for (size_t f = 0; f + 1 < faces.starts.size(); ++f)
        for (int32_t k = faces.starts[f] + 1; k + 1 < faces.starts[f + 1]; ++k) {
            const int32_t a = faces.corners[size_t(faces.starts[f])], b = faces.corners[size_t(k)], c = faces.corners[size_t(k) + 1];
            const Vec3 n = (points[size_t(b)] - points[size_t(a)]).cross(points[size_t(c)] - points[size_t(a)]);
            for (int32_t v : {a, b, c}) normals[size_t(v)] += n;
        }
    for (Vec3& n : normals) n = n.squaredNorm() > 0 ? Vec3(n.normalized()) : Vec3(Vec3::Zero());

    // Punto nuevo en medio de otros, con sus pesos y un poco hacia fuera donde la superficie se curva.
    const auto between = [&](std::span<const int32_t> of, bool curves) {
        Vec3 flat = Vec3::Zero(), sum = Vec3::Zero();
        for (int32_t v : of) flat += points[size_t(v)] / float(of.size()), sum += normals[size_t(v)] / float(of.size());
        Vec3 curved = Vec3::Zero();
        for (int32_t v : of) curved += normals[size_t(v)] * ((points[size_t(v)] - flat).dot(normals[size_t(v)]) / float(of.size()));
        // En los pliegues cerrados, como los labios y los párpados, se queda como estaba.
        const float open = curves ? std::clamp((sum.norm() - 0.6f) / 0.3f, 0.f, 1.f) : 0.f;
        out.points.push_back(flat + curved * (0.75f * open));
        std::vector<std::pair<uint8_t, float>> mixed;
        for (int32_t v : of)
            for (int32_t k = weights.starts[size_t(v)]; k < weights.starts[size_t(v) + 1]; ++k) {
                const auto it = std::find_if(mixed.begin(), mixed.end(), [&](const auto& m) { return m.first == weights.bones[size_t(k)]; });
                const float share = weights.amounts[size_t(k)] / float(of.size());
                if (it == mixed.end()) mixed.emplace_back(weights.bones[size_t(k)], share);
                else it->second += share;
            }
        for (const auto& [bone, amount] : mixed) out.weights.bones.push_back(bone), out.weights.amounts.push_back(amount);
        out.weights.starts.push_back(int32_t(out.weights.bones.size()));
        return int32_t(out.points.size()) - 1;
    };
    const auto keyOf = [](int32_t a, int32_t b) { return uint64_t(uint32_t(std::min(a, b))) << 32 | uint32_t(std::max(a, b)); };
    // Los bordes con lo que no se divide se quedan rectos, para que no se abran rendijas.
    std::unordered_set<uint64_t> straight;
    for (size_t f = 0; f + 1 < faces.starts.size(); ++f) {
        if (chosen(f)) continue;
        const int32_t first = faces.starts[f], last = faces.starts[f + 1];
        for (int32_t k = first; k < last; ++k) straight.insert(keyOf(faces.corners[size_t(k)], faces.corners[size_t(k + 1 < last ? k + 1 : first)]));
    }
    std::unordered_map<uint64_t, int32_t> middles;
    out.faces.starts.assign(1, 0);
    const auto corner = [&](int32_t point, const Vec2& uv) { out.faces.corners.push_back(point), out.faces.uvs.push_back(uv); };
    const auto close = [&](size_t f) { out.faces.starts.push_back(int32_t(out.faces.corners.size())), out.from.push_back(int32_t(f)); };
    for (size_t f = 0; f + 1 < faces.starts.size(); ++f) {
        const size_t first = size_t(faces.starts[f]), n = size_t(faces.starts[f + 1]) - first;
        const std::span<const int32_t> v(faces.corners.data() + first, n);
        const std::span<const Vec2> uv(faces.uvs.data() + first, n);
        if ((n != 3 && n != 4) || !chosen(f)) {
            for (size_t k = 0; k < n; ++k) corner(v[k], uv[k]);
            close(f);
            continue;
        }
        std::array<int32_t, 4> side{};
        std::array<Vec2, 4> sideUv;
        for (size_t k = 0; k < n; ++k) {
            const int32_t ends[2] = {v[k], v[(k + 1) % n]};
            const uint64_t key = keyOf(ends[0], ends[1]);
            const auto [it, added] = middles.try_emplace(key, 0);
            if (added) it->second = between(ends, straight.empty() || !straight.contains(key));
            side[k] = it->second;
            sideUv[k] = (uv[k] + uv[(k + 1) % n]) / 2;
        }
        if (n == 3) {
            for (size_t k = 0; k < 3; ++k) {
                corner(v[k], uv[k]), corner(side[k], sideUv[k]), corner(side[(k + 2) % 3], sideUv[(k + 2) % 3]);
                close(f);
            }
            for (size_t k = 0; k < 3; ++k) corner(side[k], sideUv[k]);
            close(f);
        } else {
            const int32_t center = between(v, true);
            const Vec2 centerUv = (uv[0] + uv[1] + uv[2] + uv[3]) / 4;
            for (size_t k = 0; k < 4; ++k) {
                corner(v[k], uv[k]), corner(side[k], sideUv[k]), corner(center, centerUv), corner(side[(k + 3) % 4], sideUv[(k + 3) % 4]);
                close(f);
            }
        }
    }
    return out;
}

/// Va juntando las piezas en una sola malla de triángulos.
struct Assembly {
    std::vector<Vec3> points;
    std::vector<int32_t> corners, look;
    std::vector<Vec2> uvs;
    std::vector<Material> materials;
    Weights weights;

    int32_t material(const Material& m) {
        materials.push_back(m);
        return int32_t(materials.size()) - 1;
    }

    /// `lookOf`: material de cada cara, o negativo para no ponerla. Los puntos sin caras se quitan.
    template <class LookOf>
    void add(const std::vector<Vec3>& from, const Faces& faces, const Weights& w, const LookOf& lookOf) {
        std::vector<int32_t> renamed(from.size(), -1);
        const auto point = [&](int32_t v) {
            int32_t& k = renamed[size_t(v)];
            if (k < 0) {
                k = int32_t(points.size());
                points.push_back(from[size_t(v)]);
                for (int32_t j = w.starts[size_t(v)]; j < w.starts[size_t(v) + 1]; ++j) {
                    weights.bones.push_back(w.bones[size_t(j)]);
                    weights.amounts.push_back(w.amounts[size_t(j)]);
                }
                weights.starts.push_back(int32_t(weights.bones.size()));
            }
            return k;
        };
        for (size_t f = 0; f + 1 < faces.starts.size(); ++f) {
            const int32_t chosen = lookOf(f);
            if (chosen < 0) continue;
            const int32_t first = faces.starts[f];
            for (int32_t k = first + 1; k + 1 < faces.starts[f + 1]; ++k) {
                for (int32_t c : {first, k, k + 1}) {
                    corners.push_back(point(faces.corners[size_t(c)]));
                    uvs.push_back(faces.uvs[size_t(c)]);
                }
                look.push_back(chosen);
            }
        }
    }
};

/// Tono de la piel como se ve en pantalla, de muy clara a muy oscura.
Vec3 skinTone(const Looks& l) {
    static const Vec3 tones[] = {{0.90f, 0.755f, 0.665f}, {0.83f, 0.655f, 0.54f}, {0.70f, 0.50f, 0.375f}, {0.50f, 0.325f, 0.23f}, {0.30f, 0.185f, 0.135f}};
    // Cada ascendencia recorre su parte de la escala.
    float from = 0, to = 0.75f;
    if (l.ancestry == "african") from = 0.42f, to = 1;
    else if (l.ancestry == "asian") from = 0.06f, to = 0.72f;
    else if (l.ancestry == "mixed") from = 0.12f, to = 0.9f;
    const float at = mix(from, to, float(std::clamp(l.skin, 0.0, 1.0))) * 4;
    const int k = std::min(int(at), 3);
    Vec3 tone = mix(tones[k], tones[k + 1], at - float(k));
    if (l.ancestry == "asian") tone = tone.cwiseProduct(Vec3(1, 1.015f, 0.95f));
    return tone;
}

std::shared_ptr<const Body> build(const Looks& l) {
    const Library& library = Library::shared();
    const std::vector<Vec3> form = sculpted(library, l);
    const auto image = [&](const std::string& file) { return textures::add(library.image(file)); };
    Random dice(uint64_t(uint32_t(l.seed)), 99);

    const auto& known = outfits();
    const auto outfit = std::find_if(known.begin(), known.end(), [&](const Outfit& o) { return l.outfit == o.id; });
    const Outfit& wears = outfit == known.end() ? known.front() : *outfit;
    std::vector<std::shared_ptr<const Part>> clothes;
    for (const char* name : l.female ? wears.woman : wears.man) clothes.push_back(library.part("wear_" + std::string(name)));

    Assembly all;
    auto body = std::make_shared<Body>();
    // El cuello se deja entero: por el borde de la ropa se ve hasta dentro.
    std::vector<uint8_t> hidden(library.base.size(), 0), neck(library.base.size(), 0);
    for (size_t i = 0; i < neck.size(); ++i) {
        float of = 0;
        for (int32_t k = library.weights.starts[i]; k < library.weights.starts[i + 1]; ++k)
            if (library.bones[library.weights.bones[size_t(k)]].name.starts_with("neck")) of += library.weights.amounts[size_t(k)];
        neck[i] = of > 0.25f;
    }
    for (const auto& c : clothes)
        for (int32_t v : c->hides) hidden[size_t(v)] = !neck[size_t(v)];

    const auto joint = [&](const char* name) {
        Vec3 sum = Vec3::Zero();
        const auto& of = library.bones[size_t(library.bone(name))].head;
        for (int32_t v : of) sum += form[size_t(v)];
        return Vec3(sum / float(of.size()));
    };
    // Las piernas que tapa una falda larga no hacen falta, y al andar podrían asomar.
    if (l.outfit == "long_skirt" || l.outfit == "robe") {
        const float high = joint("upperleg01.L").y(), low = joint("lowerleg01.L").y() * 0.4f + joint("foot.L").y() * 0.6f;
        for (size_t i = 0; i < library.bodyPoints; ++i) {
            if (form[i].y() > high || form[i].y() < low) continue;
            float of = 0;
            for (int32_t k = library.weights.starts[i]; k < library.weights.starts[i + 1]; ++k) {
                const std::string& bone = library.bones[library.weights.bones[size_t(k)]].name;
                if (bone.starts_with("upperleg") || bone.starts_with("lowerleg")) of += library.weights.amounts[size_t(k)];
            }
            if (of > 0.5f) hidden[i] = 1;
        }
    }

    // Piel.
    const std::string ancestry = l.ancestry != "mixed" ? l.ancestry : l.skin > 0.62 ? "african" : dice.unit() < 0.5 ? "asian" : "caucasian";
    const std::string skinImage = std::string(l.age < 40 ? "young" : l.age < 62 ? "middleage" : "old") + "_" + ancestry + "_" + (l.female ? "female" : "male");
    Material skin;
    const Vec3 tone = skinTone(l), usual = library.skins.at(skinImage);
    skin.color = toDisplay(toLinear(tone).cwiseQuotient(toLinear(usual))).cwiseMin(1.f);
    skin.texture = image("piel_" + skinImage + ".jpg");
    skin.bumpTexture = skin.texture;
    skin.bump = 0.0006f;
    skin.roughness = 0.56f;
    skin.skin = 1;
    const int32_t skinLook = all.material(skin);
    {
        // Se elige en el cuerpo sin forma: así la malla es la misma para todas las caras.
        const float neckLine = library.base[size_t(library.bones[size_t(library.bone("neck01"))].head.front())].y();
        const auto shown = [&](size_t f) {
            for (int32_t k = library.body.starts[f]; k < library.body.starts[f + 1]; ++k)
                if (!hidden[size_t(library.body.corners[size_t(k)])]) return true;
            return false;
        };
        const Finer smooth = finer(tuckedIn(library, form, clothes, neck), library.body, library.weights,
                                   [&](size_t f) { return library.base[size_t(library.body.corners[size_t(library.body.starts[f])])].y() > neckLine; });
        all.add(smooth.points, smooth.faces, smooth.weights, [&](size_t f) { return shown(size_t(smooth.from[f])) ? skinLook : -1; });
    }
    const Vec3 ankles[2] = {joint("foot.L"), joint("foot.R")};
    const bool trousers = l.outfit != "skirt" && l.outfit != "long_skirt" && l.outfit != "robe";
    const float hipLine = (form[size_t(library.bones[size_t(library.bone("upperleg01.L"))].head.front())]).y();
    const auto put = [&](const Part& part, std::array<int32_t, 3> looks, float back = 0) {
        std::vector<Vec3> points = fitted(part, form);
        for (Vec3& p : points) p.z() -= back;
        if (trousers && part.image.starts_with("zapat")) {  // el calcetín, por dentro del pantalón
            for (Vec3& p : points) {
                const size_t side = p.x() > 0 ? 0 : 1;
                const float amount = 0.42f * std::clamp((p.y() - ankles[side].y()) / 0.03f, 0.f, 1.f);
                p.x() += (ankles[side].x() - p.x()) * amount;
                p.z() += (ankles[side].z() - 0.005f - p.z()) * amount;
            }
        }
        const bool skirt = part.image == "blusa" || part.image == "falda" || part.image == "tunica";
        const int32_t first = int32_t(all.points.size());
        const bool jacket = part.image == "traje" || part.image == "chaqueta";
        const Weights own = skirt || jacket ? skirted(library, part, points, hipLine, jacket) : part.weights;
        const auto look = [&](size_t f) { return looks[part.group.empty() ? 0 : part.group[f]]; };
        // Los zapatos y lo que ya va muy fino se quedan como están.
        if (part.image.starts_with("zapat") || part.faces.starts.size() > 4500) all.add(points, part.faces, own, look);
        else {
            const Finer smooth = finer(points, part.faces, own, [](size_t) { return true; });
            all.add(smooth.points, smooth.faces, smooth.weights, [&](size_t f) { return look(size_t(smooth.from[f])); });
        }
        if (skirt) body->skirtFrom = first, body->skirtTo = int32_t(all.points.size());
    };

    // Ojos: el blanco, el iris hundido y encima la córnea transparente.
    Material white;
    white.texture = image("ojos.jpg");
    white.color = Vec3(0.93f, 0.92f, 0.92f);
    white.roughness = 0.05f;
    Material iris = white;
    iris.color = (l.eyes * 1.35f).cwiseMax(0.02f).cwiseMin(1.f);
    put(*library.part("eyes"), {all.material(white), all.material(iris), -1});

    Material teeth;
    teeth.texture = image("dientes.jpg");
    teeth.color = l.age > 60 ? Vec3(0.86f, 0.82f, 0.72f) : Vec3(0.95f, 0.93f, 0.88f);
    teeth.roughness = 0.22f;
    put(*library.part("teeth"), {all.material(teeth), 0, 0}, 0.0025f);
    Material tongue;
    tongue.texture = image("lengua.jpg");
    tongue.color = Vec3(0.88f, 0.66f, 0.66f);
    tongue.roughness = 0.3f;
    tongue.skin = 0.6f;
    // Va justa: un poco más adentro no asoma por la barbilla al sonreír.
    put(*library.part("tongue"), {all.material(tongue), 0, 0}, 0.010f);

    // Pelo. Las imágenes van en gris: el color es el del material.
    const Vec3 hairColor = l.hairColor.cwiseMax(0.015f).cwiseMin(1.f);
    static constexpr int kWomanBrows[] = {1, 6, 10, 3}, kManBrows[] = {12, 8, 3, 1};
    const int brow = (l.female ? kWomanBrows : kManBrows)[size_t(dice.unit() * 4)];
    Material hair;
    hair.roughness = 0.5f;
    hair.color = mix(hairColor, Vec3(0.16f, 0.11f, 0.08f), hairColor.maxCoeff() > 0.45f && l.age < 60 ? 0.55f : 0.15f);
    hair.texture = image("cejas" + std::to_string(brow) + ".png");
    put(*library.part("brows" + std::to_string(brow)), {all.material(hair), 0, 0});
    hair.color = Vec3(0.05f, 0.04f, 0.04f);
    hair.texture = image(l.female ? "pestanas2.png" : "pestanas1.png");
    put(*library.part(l.female ? "lashes2" : "lashes1"), {all.material(hair), 0, 0});
    const auto& styles = hairNames();
    if (l.hair != "none" && std::any_of(styles.begin(), styles.end(), [&](const auto& s) { return s.first == l.hair; })) {
        hair.color = hairColor;
        hair.roughness = 0.38f;
        hair.hair = 1;
        hair.texture = image("pelo_" + l.hair + ".png");
        put(*library.part("hair_" + l.hair), {all.material(hair), 0, 0});
    }

    for (const auto& part : clothes) {
        Material cloth;
        cloth.color = Vec3::Ones();
        cloth.texture = image("ropa_" + part->image + ".jpg");
        if (part->normal) cloth.normalTexture = image("ropa_" + part->image + "_n.jpg");
        cloth.roughness = part->image.starts_with("zapat") ? 0.45f : 0.85f;
        Material top = cloth, bottom = cloth;
        // Las imágenes tienen el tono medio al 78 %: se compensa para que salga el color elegido.
        top.color = (l.top / 0.9f).cwiseMax(0.01f).cwiseMin(1.f);
        bottom.color = (l.bottom / 0.9f).cwiseMax(0.01f).cwiseMin(1.f);
        const int32_t own = all.material(cloth);
        put(*part, {own, all.material(top), all.material(bottom)});
    }

    body->female = l.female;
    body->age = l.age;
    const auto middle = [&](const std::vector<int32_t>& of) {
        Vec3 sum = Vec3::Zero();
        for (int32_t v : of) sum += form[size_t(v)];
        return Vec3(sum / float(of.size()));
    };
    for (const Bone& b : library.bones) {
        body->heads.push_back(middle(b.head));
        body->tails.push_back(middle(b.tail));
    }
    // Las suelas, en el suelo; los tobillos, en el centro.
    float floor = 1e9f, barefoot = 1e9f, top = -1e9f;
    for (const Vec3& p : all.points) floor = std::min(floor, p.y());
    for (size_t i = 0; i < library.bodyPoints; ++i) barefoot = std::min(barefoot, form[i].y()), top = std::max(top, form[i].y());
    const auto at = [&](const char* name) -> Vec3& { return body->heads[size_t(library.bone(name))]; };
    const Vec3 shift(0, -floor, -(at("foot.L").z() + at("foot.R").z()) / 2);
    for (Vec3& p : all.points) p += shift;
    for (auto* list : {&body->heads, &body->tails})
        for (Vec3& p : *list) p += shift;

    Measures& m = body->measures;
    m.height = top - barefoot;
    m.thigh = (at("lowerleg01.L") - at("upperleg01.L")).norm();
    m.shin = (at("foot.L") - at("lowerleg01.L")).norm();
    m.ankle = at("foot.L").y();
    m.ball = (at("toe1-1.L").z() + at("toe3-1.L").z()) / 2 - at("foot.L").z();
    m.ballUp = (at("toe1-1.L").y() + at("toe3-1.L").y()) / 2;
    m.upperArm = (at("lowerarm01.L") - at("upperarm01.L")).norm();
    m.foreArm = (at("wrist.L") - at("lowerarm01.L")).norm();
    const Vec3 hip = at("upperleg01.L"), shoulder = at("upperarm01.L"), head = at("head"), ankle = at("foot.L");
    float chest = shoulder.z(), belly = hip.z(), chinLow = 1e9f;
    for (size_t i = 0; i < all.points.size(); ++i) {
        const Vec3& p = all.points[i];
        if (int32_t(i) >= body->skirtFrom && int32_t(i) < body->skirtTo) {  // la tela suelta no es cuerpo
            if (p.y() < hip.y() - 0.02f * m.height && p.y() > hip.y() - 0.12f * m.height) m.skirtSide = std::max(m.skirtSide, std::abs(p.x()));
            continue;
        }
        if (p.y() < m.ankle * 0.9f && p.x() > 0) {
            m.heelBack = std::max(m.heelBack, ankle.z() - p.z());
            m.toe = std::max(m.toe, p.z() - ankle.z());
        }
        const float under = hip.y() - p.y();
        if (std::abs(p.x() - hip.x()) < 0.05f && under > 0.04f * m.height && under < 0.13f * m.height && std::abs(p.z() - hip.z()) < 0.2f * m.height)
            m.seat = std::max(m.seat, hip.z() - p.z()), m.lap = std::max(m.lap, p.z() - hip.z());
        const float up = p.y() - shoulder.y();
        if (std::abs(p.x()) < 0.12f && up < -0.06f * m.height && up > -0.14f * m.height) chest = std::max(chest, p.z());
        if (std::abs(p.x()) < 0.12f && up < -0.15f * m.height && up > -0.25f * m.height) belly = std::max(belly, p.z());
        if (std::abs(p.y() - hip.y()) < 0.08f && std::abs(p.x()) < 0.2f * m.height) m.hipSide = std::max(m.hipSide, std::abs(p.x()));
    }
    for (size_t i = 0; i < library.bodyPoints; ++i) {  // la barbilla: el punto más bajo por delante de la cara
        const Vec3 p = form[i] + shift;
        if (std::abs(p.x()) < 0.01f && p.z() > head.z() + 0.045f * m.height && p.y() < head.y() + 0.02f && p.y() > head.y() - 0.06f * m.height && p.y() < chinLow) chinLow = p.y(), m.chin = p - head;
    }
    m.chestFront = chest - shoulder.z();
    m.bellyFront = belly - shoulder.z();

    body->weights = std::move(all.weights);
    {
        // Uno por casilla de dos centímetros: el más salido, que es la ropa.
        std::array<std::map<std::array<int, 4>, std::pair<float, int32_t>>, 4> best;
        const float low = at("lowerleg01.L").y() - 0.07f * m.height, high = shoulder.y() + 0.01f * m.height;
        for (size_t i = 0; i < all.points.size(); ++i) {
            const Vec3& p = all.points[i];
            if (p.y() < low || p.y() > high) continue;
            const bool skirt = int32_t(i) >= body->skirtFrom && int32_t(i) < body->skirtTo;
            float arm = 0, side[2] = {0, 0};
            for (int32_t k = body->weights.starts[i]; k < body->weights.starts[i + 1]; ++k) {
                const std::string& name = library.bones[size_t(body->weights.bones[size_t(k)])].name;
                const float w = body->weights.amounts[size_t(k)];
                if (name.starts_with("upperarm") || name.starts_with("lowerarm") || name.starts_with("wrist") || name.starts_with("finger") || name.starts_with("metacarpal") || name.starts_with("shoulder")) arm += w;
                if (name.starts_with("upperleg") || name.starts_with("lowerleg")) side[name.ends_with(".L") ? 0 : 1] += w;
            }
            if (arm > 0.2f) continue;
            const int which = skirt ? 3 : side[0] + side[1] < 0.5f ? 2 : side[0] > side[1] ? 0 : 1;
            const float cx = which >= 2 ? 0.f : which == 0 ? hip.x() : -hip.x(), out = std::hypot(p.x() - cx, p.z() - hip.z());
            const std::array<int, 4> cell{int(std::floor(p.x() / 0.02f)), int(std::floor(p.y() / 0.02f)), int(std::floor(p.z() / 0.02f)), 0};
            auto& [most, point] = best[size_t(which)].try_emplace(cell, -1.f, 0).first->second;
            if (out > most) most = out, point = int32_t(i);
        }
        for (size_t w = 0; w < 4; ++w)
            for (const auto& [cell, found] : best[w]) body->solid[w].push_back(found.second);
    }
    std::vector<int32_t> starts(all.look.size() + 1);
    for (size_t i = 0; i < starts.size(); ++i) starts[i] = int32_t(3 * i);
    body->rest = Geometry::fromPolygons(std::move(all.points), std::move(starts), std::move(all.corners));
    setMaterials(body->rest, all.materials, all.look);
    setCornerUvs(body->rest, all.uvs);
    body->covered = coveredBy(*body);
    return body;
}

}  // namespace

double usualHeight(bool female, double age) {
    static constexpr double kAt[] = {1, 5, 8, 10, 12, 14, 16, 18, 50, 90};
    static constexpr double kWoman[] = {0.75, 1.09, 1.27, 1.39, 1.51, 1.59, 1.62, 1.635, 1.63, 1.57};
    static constexpr double kMan[] = {0.76, 1.10, 1.28, 1.39, 1.50, 1.64, 1.73, 1.765, 1.76, 1.69};
    const double* tall = female ? kWoman : kMan;
    if (age <= kAt[0]) return tall[0];
    for (size_t i = 1; i < std::size(kAt); ++i)
        if (age <= kAt[i]) return tall[i - 1] + (tall[i] - tall[i - 1]) * (age - kAt[i - 1]) / (kAt[i] - kAt[i - 1]);
    return tall[std::size(kAt) - 1];
}

const std::vector<std::pair<std::string, std::string>>& hairNames() {
    static const std::vector<std::pair<std::string, std::string>> list{
        {"long", "Melena larga"}, {"midlength", "Media melena"}, {"bangs", "Media melena con flequillo"}, {"bob", "Corto con flequillo largo"}, {"ponytail", "Coleta"}, {"braid", "Trenza"},
        {"short", "Corto natural"}, {"crew", "Corto rizado"}, {"side", "Corto peinado atrás"}, {"swept", "Corto con flequillo de lado"}, {"afro", "Afro"}, {"none", "Sin pelo"}};
    return list;
}

const std::vector<std::pair<std::string, std::string>>& outfitNames() {
    static const auto list = [] {
        std::vector<std::pair<std::string, std::string>> out;
        for (const Outfit& o : outfits()) out.emplace_back(o.id, o.label);
        return out;
    }();
    return list;
}

uint64_t Looks::key() const {
    Hasher h;
    for (double v : {double(female), age, weight, muscle, height, double(seed), skin}) h.add(v);
    for (const Vec3& v : {hairColor, eyes, top, bottom})
        for (int i = 0; i < 3; ++i) h.add(double(v[i]));
    for (const std::string& s : {ancestry, hair, outfit}) h.add(s);
    return h.value();
}

std::shared_ptr<const Body> bodyOf(const Looks& looks) {
    static std::mutex mutex;
    static std::list<std::pair<uint64_t, std::shared_ptr<const Body>>> kept;  // las usadas hace menos, delante
    constexpr size_t kMost = 16;
    const uint64_t key = looks.key();
    {
        const std::lock_guard lock(mutex);
        for (auto it = kept.begin(); it != kept.end(); ++it)
            if (it->first == key) {
                kept.splice(kept.begin(), kept, it);
                return it->second;
            }
    }
    auto made = build(looks);
    const std::lock_guard lock(mutex);
    kept.emplace_front(key, made);
    if (kept.size() > kMost) kept.pop_back();
    return made;
}

}  // namespace ff::people
