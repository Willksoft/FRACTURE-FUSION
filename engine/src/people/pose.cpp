// Convierte la actuación en giros de cada hueso y mueve la malla con ellos.
#include "people/pose.h"

#include "parallel.h"
#include "random.h"

#include <algorithm>
#include <cmath>

namespace ff::people {
namespace {

using Mat3 = Eigen::Matrix3f;
constexpr float kPiF = float(kPi);
constexpr float rad(float degrees) { return degrees * kPiF / 180; }

float mix(float a, float b, float t) { return a + (b - a) * t; }
Vec3 mix(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
Mat3 around(const Vec3& axis, float angle) { return Eigen::AngleAxisf(angle, axis).toRotationMatrix(); }
Mat3 aroundX(float a) { return around(Vec3::UnitX(), a); }
Mat3 aroundY(float a) { return around(Vec3::UnitY(), a); }
Mat3 aroundZ(float a) { return around(Vec3::UnitZ(), a); }
/// Giro dado como eje por ángulo.
Mat3 turned(const Vec3& v) {
    const float a = v.norm();
    return a < 1e-7f ? Mat3(Mat3::Identity()) : around(v / a, a);
}
/// Una parte de un giro.
Mat3 part(const Mat3& m, float amount) {
    const Eigen::AngleAxisf a(m);
    return around(a.axis(), a.angle() * amount);
}
/// Base con el primer eje en `main` y el segundo lo más cerca posible de `side`.
Mat3 frame(const Vec3& main, const Vec3& side) {
    const Vec3 a = main.normalized();
    Vec3 b = side - a * a.dot(side);
    if (b.squaredNorm() < 1e-10f) b = a.unitOrthogonal();
    b.normalize();
    Mat3 m;
    m << a, b, a.cross(b);
    return m;
}
/// Lo que tiene `side` de perpendicular a `main`. Cuando casi van en la misma
/// dirección manda `other`: si no, el resultado daría la vuelta de golpe.
Vec3 beside(const Vec3& main, const Vec3& side, const Vec3& other) {
    const Vec3 a = main.normalized(), b = side.normalized(), c = other.normalized();
    const Vec3 across = b - a * a.dot(b);
    const float lost = 1 - across.norm();
    return across + (c - a * a.dot(c)) * (1.2f * lost * lost * lost);
}
/// Menor giro que lleva una dirección a otra.
Mat3 swing(const Vec3& from, const Vec3& to) {
    const Vec3 a = from.normalized(), b = to.normalized(), side = a.cross(b);
    const float w = 1 + a.dot(b);
    // Media vuelta: vale cualquier eje que sea perpendicular.
    if (w < 1e-5f) return Eigen::AngleAxisf(float(kPi), a.unitOrthogonal()).toRotationMatrix();
    return Eigen::Quaternionf(w, side.x(), side.y(), side.z()).normalized().toRotationMatrix();
}
/// Ángulo que gira `m` alrededor de un eje, sin contar lo demás.
float twist(const Mat3& m, const Vec3& axis) {
    const Eigen::Quaternionf q(m);
    float a = 2 * std::atan2(q.vec().dot(axis), q.w());
    if (a > kPiF) a -= 2 * kPiF;
    if (a < -kPiF) a += 2 * kPiF;
    return a;
}
float softMin(float a, float b, float soft) {
    const float h = std::max(soft - std::abs(a - b), 0.f) / soft;
    return std::min(a, b) - h * h * soft * 0.25f;
}

/// Variación suave entre -1 y 1, distinta para cada semilla. `rate`: cambios por segundo.
float drift(uint64_t seed, double t, double rate) {
    const double x = t * rate + 1000, k = std::floor(x);
    const auto value = [&](double at) { return float(Random(seed, uint64_t(int64_t(at))).unit() * 2 - 1); };
    return mix(value(k), value(k + 1), ease(x - k));
}

struct Unit {
    const char* name;
    float amount;
};

/// Cara de cada emoción, sumando gestos sueltos.
std::vector<Unit> faceOf(Deed mood) {
    switch (mood) {
        case Deed::Happy:
            return {{"MouthLeftPullUp", 0.75f}, {"MouthRightPullUp", 0.75f}, {"MouthLeftPullSide", 0.35f}, {"MouthRightPullSide", 0.35f}, {"LeftCheekUp", 0.6f}, {"RightCheekUp", 0.6f},
                    {"LeftLowerLidUp", 0.35f}, {"RightLowerLidUp", 0.35f}, {"NasolabialDeepener", 0.3f}, {"UpperLipUp", 0.28f}, {"JawDrop", 0.06f}, {"LeftOuterBrowUp", 0.15f}, {"RightOuterBrowUp", 0.15f}};
        case Deed::Sad:
            return {{"LeftInnerBrowUp", 0.52f}, {"RightInnerBrowUp", 0.52f}, {"MouthLeftPullDown", 0.6f}, {"MouthRightPullDown", 0.6f}, {"LeftUpperLidClosed", 0.05f}, {"RightUpperLidClosed", 0.05f},
                    {"lowerLipUp", 0.25f}, {"NasolabialDeepener", 0.2f}};
        case Deed::Angry:
            return {{"LeftBrowDown", 0.7f}, {"RightBrowDown", 0.7f}, {"NoseWrinkler", 0.35f}, {"LeftLowerLidUp", 0.4f}, {"RightLowerLidUp", 0.4f}, {"LeftUpperLidOpen", 0.25f}, {"RightUpperLidOpen", 0.25f},
                    {"MouthLeftPullDown", 0.35f}, {"MouthRightPullDown", 0.35f}, {"lowerLipUp", 0.35f}, {"ChinForward", 0.2f}};
        case Deed::Afraid:
            return {{"LeftInnerBrowUp", 0.52f}, {"RightInnerBrowUp", 0.52f}, {"LeftOuterBrowUp", 0.35f}, {"RightOuterBrowUp", 0.35f}, {"LeftUpperLidOpen", 0.8f}, {"RightUpperLidOpen", 0.8f},
                    {"MouthLeftPullSide", 0.45f}, {"MouthRightPullSide", 0.45f}, {"MouthLeftPlatysma", 0.4f}, {"MouthRightPlatysma", 0.4f}, {"JawDrop", 0.12f}};
        case Deed::Surprised:
            return {{"LeftInnerBrowUp", 0.55f}, {"RightInnerBrowUp", 0.55f}, {"LeftOuterBrowUp", 0.75f}, {"RightOuterBrowUp", 0.75f}, {"LeftUpperLidOpen", 0.8f}, {"RightUpperLidOpen", 0.8f}, {"JawDrop", 0.38f}};
        case Deed::Serious:
            return {{"LeftBrowDown", 0.35f}, {"RightBrowDown", 0.35f}, {"LeftLowerLidUp", 0.15f}, {"RightLowerLidUp", 0.15f}, {"MouthLeftPullDown", 0.12f}, {"MouthRightPullDown", 0.12f}, {"lowerLipUp", 0.12f}};
        case Deed::Disgust:
            return {{"NoseWrinkler", 0.9f}, {"UpperLipUp", 0.55f}, {"LeftBrowDown", 0.36f}, {"RightBrowDown", 0.36f}, {"NasolabialDeepener", 0.6f}, {"MouthLeftPullDown", 0.4f}, {"MouthRightPullDown", 0.4f},
                    {"LeftLowerLidUp", 0.4f}, {"RightLowerLidUp", 0.4f}, {"lowerLipUp", 0.25f}};
        default: return {};
    }
}

/// Postura que acompaña a la emoción, en radianes.
struct Bearing {
    float headPitch = 0, headTilt = 0, chest = 0, shoulders = 0;
};
Bearing bearingOf(Deed mood) {
    switch (mood) {
        case Deed::Happy: return {rad(-3), rad(2), rad(-2.5f), 0};
        case Deed::Sad: return {rad(8), rad(3), rad(6), rad(-3)};
        case Deed::Angry: return {rad(5), 0, rad(3), rad(4)};
        case Deed::Afraid: return {rad(-2), 0, rad(-4), rad(9)};
        case Deed::Surprised: return {rad(-5), 0, rad(-4), rad(4)};
        case Deed::Disgust: return {rad(-4), rad(5), rad(-4), rad(2)};
        default: return {};
    }
}

/// Dónde va una mano. Los puntos se miden desde el hombro, con X hacia fuera del
/// cuerpo, Y hacia arriba y Z hacia delante, y las longitudes en brazos.
struct Arm {
    Vec3 wrist = Vec3(0.13f, -0.97f, 0.08f);
    Vec3 elbow = Vec3(0.35f, 0, -1);   ///< Hacia dónde apunta el codo.
    Vec3 fingers = Vec3(0, -1, 0.12f);
    Vec3 palm = Vec3(-1, 0, -0.45f);   ///< Hacia dónde mira la palma.
    float curl = 0.30f, index = 0.22f, thumb = 0.18f;  ///< Cuánto se cierran los dedos, en radianes por falange.
    float tuck = 0.55f;                ///< Cuánto se arrima el pulgar a los demás dedos.
    float shrug = 0;                   ///< Hombro arriba, en radianes.
};
Arm mix(const Arm& a, const Arm& b, float t) {
    // Entre dos direcciones opuestas se pasa por delante, como hace una mano: por
    // el camino recto habría un momento sin dirección, y la mano daría un latigazo.
    const auto passing = [t](const Vec3& from, const Vec3& to, const Vec3& through) {
        const Vec3 u = from.normalized(), v = to.normalized();
        return Vec3(mix(u, v, t) + through * (2 * t * (1 - t) * (1 - u.dot(v))));
    };
    // La muñeca tampoco pasa por el hombro: rodea por delante.
    const Vec3 wrist = mix(a.wrist, b.wrist, t) + Vec3(0, 0, 0.8f * t * (1 - t) * (1 - a.wrist.normalized().dot(b.wrist.normalized())));
    return {wrist, mix(a.elbow, b.elbow, t), passing(a.fingers, b.fingers, Vec3(0, 0, 1)), passing(a.palm, b.palm, Vec3(-1, 0, 0)),
            mix(a.curl, b.curl, t), mix(a.index, b.index, t), mix(a.thumb, b.thumb, t), mix(a.tuck, b.tuck, t), mix(a.shrug, b.shrug, t)};
}

float window(double t, double from, double rise, double to, double fall) { return ease((t - from) / rise) * (1 - ease((t - to) / fall)); }

constexpr double kTalk = 4;  ///< Lo que dura «habla» si no se dice.

/// Las manos de quien habla: gestos sueltos que marcan una idea y vuelven a su sitio,
/// unas veces con una mano y otras con las dos, no las dos en alto todo el rato.
Arm talking(const Arm& rest, int side, double since, uint64_t seed, float sit) {
    constexpr double kEvery = 2.1;
    const double x = since / kEvery, k = std::floor(x);
    const auto chance = [&](int which) { return float(Random(mix64(seed + 0x7a1c), uint64_t(int64_t(k)) * 8 + uint64_t(which)).unit()); };
    // La derecha gesticula más que la izquierda.
    const float who = chance(0);
    const bool both = who > 0.62f, mine = both || (side == 1) == (who < 0.45f);
    const double u = (x - k) * kEvery, start = 0.25 * double(chance(1)) + (side == 0 ? 0.05 : 0.0), hold = 0.55 + 0.35 * double(chance(2));
    const float up = float(window(u, start, 0.5, start + 0.5 + hold - 0.1, 0.6));
    Arm out = rest;
    // Mientras tanto, el brazo que no gesticula queda suelto, algo doblado.
    out.wrist += Vec3(0, 0.03f, 0.07f) * (1 - sit);
    if (!mine) return out;
    Arm g;
    g.elbow = Vec3(0.35f, -1, -0.7f);
    g.tuck = 0.25f;
    switch (int(chance(3) * 3.999f)) {
        case 0:  // la mano abierta, como quien ofrece algo
            g.wrist = Vec3(0.22f, -0.56f, 0.46f), g.fingers = Vec3(0.35f, 0.15f, 1), g.palm = Vec3(-0.3f, 1, 0.15f);
            g.curl = 0.24f, g.index = 0.14f, g.thumb = 0;
            break;
        case 1:  // los dedos juntos, para precisar
            g.wrist = Vec3(0.08f, -0.50f, 0.48f), g.fingers = Vec3(-0.12f, 0.45f, 1), g.palm = Vec3(-1, -0.15f, 0.2f);
            g.curl = 0.62f, g.index = 0.50f, g.thumb = 0.45f;
            break;
        case 2:  // de canto, marcando
            g.wrist = Vec3(0.10f, -0.56f, 0.45f), g.fingers = Vec3(-0.10f, 0.20f, 1), g.palm = Vec3(-1, 0.25f, 0);
            g.curl = 0.28f, g.index = 0.18f, g.thumb = 0.05f;
            break;
        default:  // hacia fuera, quitando importancia
            g.wrist = Vec3(0.30f, -0.62f, 0.38f), g.fingers = Vec3(0.45f, -0.05f, 1), g.palm = Vec3(-0.7f, 0.45f, 0.3f);
            g.curl = 0.30f, g.index = 0.22f, g.thumb = 0.05f;
    }
    // Cada persona, y cada vez, un poco distinto. En medio, un golpecito de mano con la palabra que importa.
    g.wrist += Vec3(0.05f * (chance(4) - 0.5f), 0.10f * (chance(5) - 0.5f), 0.06f * (chance(6) - 0.5f));
    const float tap = float(std::sin(kPi * std::clamp((u - start - 0.45) / 0.42, 0.0, 1.0)));
    g.wrist += Vec3(0, -0.045f * tap * tap, 0.02f * tap * tap);
    return mix(out, g, up);
}

/// Huesos en una postura. Los giros se dan en los ejes del cuerpo en reposo y se
/// suman a los del hueso del que cuelgan.
class Rig {
public:
    Rig(const Library& library, const Body& body) : library_(library), body_(body), local_(library.bones.size(), Mat3::Identity()), turn_(local_), place_(body.heads), pinned_(library.bones.size(), 0) {}

    int bone(const std::string& name) const { return library_.bone(name); }
    Mat3& local(const std::string& name) { return local_[size_t(bone(name))]; }
    const Mat3& turn(int b) const { return turn_[size_t(b)]; }
    const Vec3& place(int b) const { return place_[size_t(b)]; }
    const Vec3& rest(int b) const { return body_.heads[size_t(b)]; }
    Vec3 follow(int b, const Vec3& restPoint) const { return turn(b) * (restPoint - rest(b)) + place(b); }

    void setRoot(const Mat3& whole, const Vec3& where) { rootTurn_ = whole, rootPlace_ = where; }
    /// Pone el giro total de un hueso cuyo padre ya está colocado, y lo coloca.
    void aim(int b, const Mat3& whole) {
        const int parent = library_.bones[size_t(b)].parent;
        local_[size_t(b)] = turn(parent).transpose() * whole;
        settle(b);
    }
    void settle(int b) {
        const int parent = library_.bones[size_t(b)].parent;
        if (parent < 0) {
            turn_[size_t(b)] = rootTurn_ * local_[size_t(b)];
            place_[size_t(b)] = rootPlace_;
            return;
        }
        turn_[size_t(b)] = turn(parent) * local_[size_t(b)];
        if (!pinned_[size_t(b)]) place_[size_t(b)] = follow(parent, rest(b));
    }
    /// Lleva un hueso ya girado a un punto concreto.
    void put(int b, const Vec3& where) { place_[size_t(b)] = where; pinned_[size_t(b)] = 1; }
    void settleAll() {
        for (size_t b = 0; b < local_.size(); ++b) settle(int(b));
    }

    std::vector<Vec3> mesh() const {
        const auto& points = body_.rest.positions();
        const Weights& w = body_.weights;
        std::vector<Eigen::Matrix<float, 3, 4>> moves(local_.size());
        for (size_t b = 0; b < moves.size(); ++b) moves[b] << turn_[b], place_[b] - turn_[b] * body_.heads[b];
        std::vector<Vec3> out(points.size());
        parallelFor(points.size(), 2048, [&](size_t i) {
            Eigen::Matrix<float, 3, 4> m = Eigen::Matrix<float, 3, 4>::Zero();
            for (int32_t k = w.starts[i]; k < w.starts[i + 1]; ++k) m += moves[w.bones[size_t(k)]] * w.amounts[size_t(k)];
            out[i] = m.leftCols<3>() * points[i] + m.col(3);
        });
        return out;
    }

    /// Solo algunos puntos.
    std::vector<Vec3> mesh(const std::vector<int32_t>& some) const {
        const auto& points = body_.rest.positions();
        const Weights& w = body_.weights;
        std::vector<Vec3> out(some.size(), Vec3::Zero());
        for (size_t k = 0; k < some.size(); ++k) {
            const size_t i = size_t(some[k]);
            for (int32_t j = w.starts[i]; j < w.starts[i + 1]; ++j) out[k] += follow(w.bones[size_t(j)], points[i]) * w.amounts[size_t(j)];
        }
        return out;
    }

private:
    const Library& library_;
    const Body& body_;
    std::vector<Mat3> local_, turn_;
    std::vector<Vec3> place_;
    std::vector<uint8_t> pinned_;
    Mat3 rootTurn_ = Mat3::Identity();
    Vec3 rootPlace_ = Vec3::Zero();
};

/// Un muslo o el tronco ya en su postura, con ropa, para que las manos no lo atraviesen.
class Core {
public:
    Core(const Vec3& from, const Vec3& to, std::vector<Vec3> skin) : from_(from), axis_((to - from).normalized()), length_((to - from).norm()), skin_(std::move(skin)) {}

    /// Lo que hay que mover un punto para que quede a `gap` por encima de la superficie.
    /// Varía sin saltos con la postura. `prefer`: hacia dónde salir si está muy dentro.
    Vec3 exit(const Vec3& p, float gap, const Vec3& prefer) const {
        const float at = (p - from_).dot(axis_);
        // Más allá de los extremos cuenta cada vez menos, para que nada entre ni salga de golpe.
        gap -= 2.5f * (std::max(-at, 0.f) + std::max(at - length_ - 0.05f, 0.f));
        if (gap < -0.35f) return Vec3::Zero();
        Vec3 off = p - from_ - axis_ * at;
        const float reach = off.norm();
        if (reach > 0.4f) return Vec3::Zero();
        off += (prefer - axis_ * prefer.dot(axis_)) * (0.6f * std::max(0.08f - reach, 0.f)) + axis_.unitOrthogonal() * 1e-5f;
        const Vec3 way = off.normalized();
        float height = -1;
        for (const Vec3& s : skin_) {
            const Vec3 q = s - from_;
            const float along = q.dot(axis_) - at;
            if (std::abs(along) > 0.08f) continue;
            const float up = q.dot(way);
            const float aside = std::max(q.squaredNorm() - (along + at) * (along + at) - up * up, 0.f) + along * along;
            if (aside < 0.0064f) height = std::max(height, up - 40 * aside);
        }
        const float missing = height + gap - reach;
        return missing > 0 && height > 0 ? Vec3(way * missing) : Vec3(Vec3::Zero());
    }

private:
    Vec3 from_, axis_;
    float length_;
    std::vector<Vec3> skin_;
};

/// Cerca de estirarse del todo, la distancia se acorta poco a poco: si no, la
/// rodilla se estiraría de golpe.
float eased(float length, float most) {
    const float from = 0.965f * most, room = 0.0345f * most;
    return length <= from ? length : from + room * (1 - std::exp(-(length - from) / room));
}

/// Codo o rodilla de una cadena de dos huesos que va de `from` a `to`, doblada hacia `pole`.
struct Bent {
    Vec3 first, second, hinge;  ///< Direcciones de los dos huesos y eje de la articulación.
};
Bent bent(const Vec3& from, const Vec3& to, float a, float b, const Vec3& pole) {
    Vec3 line = to - from;
    const float length = std::max(eased(line.norm(), a + b), std::abs(a - b) + 1e-3f);
    line = line.squaredNorm() > 1e-10f ? Vec3(line.normalized()) : Vec3(-Vec3::UnitY());
    Vec3 side = pole - line * line.dot(pole);
    side = side.squaredNorm() > 1e-10f ? Vec3(side.normalized()) : Vec3(line.unitOrthogonal());
    const float along = (a * a - b * b + length * length) / (2 * length), out = std::sqrt(std::max(a * a - along * along, 0.f));
    const Vec3 middle = line * along + side * out;
    return {middle / a, (line * length - middle) / b, side.cross(line).normalized()};
}

/// Reúne los gestos de la cara y los convierte en giros.
class Face {
public:
    explicit Face(const Library& library) : library_(library), turns_(library.bones.size(), Vec3::Zero()) {}
    void add(std::string_view unit, float amount) {
        const auto it = library_.faceUnits.find(unit);
        if (it == library_.faceUnits.end() || amount == 0) return;
        for (const auto& [bone, v] : it->second) turns_[size_t(bone)] += v * amount;
    }
    void both(const char* unit, float amount) {
        add(std::string("Left") + unit, amount);
        add(std::string("Right") + unit, amount);
    }
    const Vec3& turn(size_t bone) const { return turns_[bone]; }

private:
    const Library& library_;
    std::vector<Vec3> turns_;
};

void speak(Face& face, const Mouth& m) {
    const auto a = [&](Mouth::Shape s) { return m.amount[s]; };
    // Con los labios juntos o el labio entre los dientes, la mandíbula no puede estar abierta.
    const float shut = std::clamp(a(Mouth::Closed) + 0.75f * a(Mouth::TeethLip), 0.f, 1.f);
    // Al hablar normal la mandíbula baja poco, y casi nada en la «i», la «u» y las consonantes: la
    // diferencia entre unas y otras es lo que se lee en la boca.
    const float open = (0.44f * a(Mouth::Open) + 0.08f * a(Mouth::Wide) + 0.17f * a(Mouth::Round) + 0.05f * a(Mouth::Pucker) + 0.06f * a(Mouth::Tongue)) * (1 - shut);
    face.add("JawDrop", open);
    face.add("MouthLeftPullSide", 0.55f * a(Mouth::Wide) + 0.10f * a(Mouth::Open));
    face.add("MouthRightPullSide", 0.55f * a(Mouth::Wide) + 0.10f * a(Mouth::Open));
    face.add("UpperLipUp", 0.40f * a(Mouth::Open) + 0.45f * a(Mouth::Wide) + 0.22f * a(Mouth::TeethLip));
    face.add("lowerLipDown", (0.18f * a(Mouth::Open) + 0.25f * a(Mouth::Wide)) * (1 - shut));
    face.add("LipsKiss", 0.50f * a(Mouth::Round) + 0.95f * a(Mouth::Pucker));
    face.add("lowerLipForward", 0.25f * a(Mouth::Pucker) + 0.15f * a(Mouth::Round));
    face.add("lowerLipUp", 0.18f * a(Mouth::Closed) + 0.30f * a(Mouth::TeethLip));
    face.add("lowerLipBackward", 0.25f * a(Mouth::Closed) + 0.40f * a(Mouth::TeethLip));
    face.add("UpperLipBackward", 0.20f * a(Mouth::Closed));
    face.add("TonguePointUp", 0.8f * a(Mouth::Tongue));
    face.add("TongueUp", 0.35f * a(Mouth::Tongue));
}

bool usesArms(Deed d) { return d == Deed::Wave || d == Deed::Point || d == Deed::Shrug || d == Deed::Think || d == Deed::CrossArms || d == Deed::Talk || d == Deed::LooseArms; }
bool isMood(Deed d) { return d >= Deed::Calm; }

}  // namespace

Performance::Performance(std::shared_ptr<const Body> body, std::vector<Order> orders, const Vec3& position, float heading, int seed)
    : body_(std::move(body)), orders_(std::move(orders)),
      path_(orders_, position, heading, {body_->measures.thigh + body_->measures.shin, body_->measures.height, body_->age}), seed_(mix64(uint64_t(uint32_t(seed)) + 0x51f7)), aims_(orders_.size()) {
    for (size_t i = 0; i < orders_.size(); ++i) {
        const Order& o = orders_[i];
        if (o.deed != Deed::Point) continue;
        // El brazo se elige al empezar, y baja si lo que señala va a quedar a la espalda.
        const auto seen = [&](double t) {
            const Stance s = path_.at(t);
            return Vec3(aroundY(s.heading).transpose() * (o.point - s.root));
        };
        aims_[i].left = seen(o.at + 0.4).x() > 0;
        aims_[i].lasts = o.lasts > 0 ? o.lasts : 2.4;
        for (double u = 0.3; u < std::min(aims_[i].lasts + 0.6, 60.0); u += 0.05) {
            const Vec3 d = seen(o.at + u);
            if (d.z() > 0.12f * Vec2(d.x(), d.z()).norm() + 0.1f) continue;
            aims_[i].lasts = std::max(0.35, u - 0.6);
            break;
        }
    }
}

std::vector<Vec3> Performance::at(double t, const Mouth& mouth) const {
    const Library& library = Library::shared();
    const Measures& m = body_->measures;
    Rig rig(library, *body_);
    const Stance s = path_.at(t);
    const float tall = m.height, still = 1 - ease(double(s.speed) / 0.5), sit = s.sit;
    const auto wander = [&](uint64_t which, double rate) { return drift(mix64(seed_ + which), t, rate); };

    // --- Ánimo ---
    Face face(library);
    Bearing bearing;
    {
        std::vector<float> share;  // cuánto queda de cada emoción
        std::vector<const Order*> moods;
        for (const Order& o : orders_) {
            if (!isMood(o.deed) || t < o.at) continue;
            const float in = o.at <= 0 ? 1.f : ease((t - o.at) / 0.55);
            for (float& v : share) v *= 1 - in;
            share.push_back(in);
            moods.push_back(&o);
        }
        // Al hablar manda lo que se dice: la emoción se queda en los ojos, las cejas y las comisuras.
        float said = 0;
        for (const float v : mouth.amount) said += v;
        const float speaking = ease(double(said) * 1.6), rounded = std::min(mouth.amount[Mouth::Round] + mouth.amount[Mouth::Pucker], 1.f);
        for (size_t i = 0; i < moods.size(); ++i) {
            // La sorpresa y el susto se van pasando: nadie sigue boquiabierto a los tres segundos.
            const float worn = moods[i]->deed == Deed::Surprised ? 0.6f : moods[i]->deed == Deed::Afraid ? 0.3f : 0.f;
            const float k = share[i] * float(moods[i]->amount) * (1 - worn * ease((t - moods[i]->at - 1.2) / 1.8));
            if (k <= 0) continue;
            // Una emoción sostenida respira un poco: no es una máscara.
            const float alive = k * (1 + 0.10f * wander(40, 0.5));
            for (const Unit& u : faceOf(moods[i]->deed)) {
                const std::string_view name = u.name;
                const float open = 1 - mouth.amount[Mouth::Closed];
                float left = 1;
                if (name == "JawDrop") left = 0.10f * open;
                else if (name.starts_with("lowerLip") || name.starts_with("UpperLip")) left = 0.4f * open;
                else if (name.starts_with("Mouth")) left = 0.75f - 0.45f * rounded;
                face.add(name, alive * u.amount * mix(1.f, left, speaking));
            }
            const Bearing b = bearingOf(moods[i]->deed);
            bearing.headPitch += b.headPitch * k, bearing.headTilt += b.headTilt * k, bearing.chest += b.chest * k, bearing.shoulders += b.shoulders * k;
        }
    }

    // --- Cadera y pies ---
    const int hips[2] = {rig.bone("upperleg01.L"), rig.bone("upperleg01.R")}, knees[2] = {rig.bone("lowerleg01.L"), rig.bone("lowerleg01.R")},
              feet[2] = {rig.bone("foot.L"), rig.bone("foot.R")};
    const Mat3 facing = aroundY(s.heading);
    const Vec3 ahead = facing.col(2), left = facing.col(0);
    const float reach = m.thigh + m.shin;
    Vec3 ankles[2];
    Mat3 soles[2];
    for (int f = 0; f < 2; ++f) {
        const Foot& foot = s.feet[f];
        const Mat3 way = aroundY(foot.heading), tip = way * aroundX(foot.pitch);
        const Vec3 forward = way.col(2);
        // Con el talón levantado gira sobre la bola del pie; con la punta levantada, sobre el talón.
        ankles[f] = foot.pitch >= 0 ? Vec3(foot.ground + forward * m.ball + Vec3(0, m.ballUp, 0) + tip * Vec3(0, m.ankle - m.ballUp, -m.ball)) : Vec3(foot.ground - forward * m.heelBack + tip * Vec3(0, m.ankle, m.heelBack));
        ankles[f].y() += foot.lift + (m.toe - m.ball) * std::sin(std::max(foot.pitch - foot.toes, 0.f));
        const Vec3 rest = body_->heads[size_t(rig.bone(f == 0 ? "toe3-1.L" : "toe3-1.R"))] - body_->heads[size_t(feet[f])];
        soles[f] = tip * aroundY(-std::atan2(rest.x(), rest.z()));
    }
    // Cuánto va un pie por delante del otro: de ahí salen el giro de la cadera y el braceo.
    const float stride = std::clamp(ahead.dot(ankles[0] - ankles[1]) / (0.66f * reach / 0.85f), -1.3f, 1.3f) * (1 - sit);
    const float leaning = s.feet[0].load - s.feet[1].load;
    const float idle = still * (1 - sit), shift = idle * wander(1, 0.13);
    Vec3 pelvis = s.root + left * (0.018f * leaning * (1 - still) + 0.016f * shift + 0.004f * idle * wander(2, 0.6)) + ahead * (0.006f * idle * wander(3, 0.4) + 0.02f * s.run);
    const Vec3 restHip = (body_->heads[size_t(hips[0])] + body_->heads[size_t(hips[1])]) / 2;
    const Mat3 pelvisTurn = facing * aroundY(rad(-5.5f) * stride + rad(1.5f) * shift) * aroundZ(rad(-2.2f) * leaning * (1 - still) + rad(-1.6f) * shift) *
                            aroundX(rad(3) * s.run + rad(-7) * sit + s.bend * 0.5f);
    float height = s.root.y() + m.ankle + reach * 0.985f;
    for (int f = 0; f < 2; ++f) {
        const Vec3 hip = pelvis + pelvisTurn * (body_->heads[size_t(hips[f])] - restHip);
        const float flat = Vec2(hip.x() - ankles[f].x(), hip.z() - ankles[f].z()).norm(), most = reach * 0.985f;
        height = softMin(height, ankles[f].y() + std::sqrt(std::max(most * most - flat * flat, 0.f)) + 0.12f * s.feet[f].air - (hip.y() - pelvis.y()), 0.03f);
    }
    height -= 0.004f * tall * (1 - still) + s.run * (0.030f + 0.028f * std::cos(2 * kPiF * (s.beat - 0.32f))) * tall / 1.7f;
    if (sit > 0) {
        const float seat = s.root.y() + 0.462f + m.seat, knee = s.root.y() + m.ankle + m.shin;
        const float drop = std::min(std::abs(knee - seat), 0.85f * m.thigh);
        // Si los pies no llegan al suelo, cuelgan.
        const float hang = std::max(0.f, seat - knee - 0.85f * m.thigh);
        for (Vec3& a : ankles) a.y() += hang * sit;
        pelvis -= ahead * (std::sqrt(m.thigh * m.thigh - drop * drop) * ease(double(sit) * 1.15));
        height = mix(height, seat, sit);
    }
    pelvis.y() = height;
    rig.setRoot(pelvisTurn, pelvis - pelvisTurn * (restHip - body_->heads[0]));

    // --- Tronco ---
    const double breathing = t * (0.27 + 0.02 * wander(4, 0.05)) + double(seed_ % 100) / 100;
    const float breath = float(std::sin(2 * kPi * breathing)) * (1 + 0.8f * s.run);
    float lean = bearing.chest + rad(0.8f) * (1 - still) + rad(7) * s.run + s.bend + rad(5) * sit * (1 - s.bend) + rad(0.6f) * wander(5, 0.3);
    float twistUp = rad(9) * stride * (1 + 0.6f * s.run), side = rad(1.6f) * leaning * (1 - still) + rad(1.4f) * shift;
    float headPitch = bearing.headPitch, headTilt = bearing.headTilt + rad(1.2f) * wander(6, 0.35), headYaw = rad(1.5f) * wander(7, 0.4);
    headPitch += rad(1.0f) * wander(8, 0.45);

    // Al hablar, la cabeza y las cejas marcan el ritmo.
    const float loud = mouth.talking ? mouth.loud : 0;
    headPitch += loud * rad(2.6f) * wander(20, 1.7);
    headYaw += loud * rad(2.2f) * wander(21, 1.2);
    headTilt += loud * rad(1.8f) * wander(22, 0.9);
    lean += loud * rad(1.0f) * wander(23, 0.8);
    face.both("InnerBrowUp", loud * 0.28f * std::max(0.f, wander(24, 1.3) + 0.2f));
    face.both("OuterBrowUp", loud * 0.30f * std::max(0.f, wander(24, 1.3) + 0.1f));

    // Gestos de la cabeza.
    for (const Order& o : orders_) {
        if (o.deed != Deed::Nod && o.deed != Deed::Shake) continue;
        const double lasts = o.lasts > 0 ? o.lasts : o.deed == Deed::Nod ? 1.3 : 1.5;
        if (t < o.at || t > o.at + lasts) continue;
        const double fade = std::min(0.35, lasts / 3);
        const float k = window(t, o.at, fade, o.at + lasts - fade, fade);
        if (o.deed == Deed::Nod) headPitch += k * rad(9) * float(std::sin(2 * kPi * 1.55 * (t - o.at))) + k * rad(3);
        else headYaw += k * rad(15) * float(std::sin(2 * kPi * 1.25 * (t - o.at)));
    }

    // --- Mirada ---
    constexpr const char* kSpine[] = {"spine05", "spine04", "spine03", "spine02", "spine01"};
    constexpr float kLean[] = {0.10f, 0.24f, 0.26f, 0.26f, 0.14f};
    const auto bendSpine = [&](float turnMore) {
        for (size_t i = 0; i < 5; ++i)
            rig.local(kSpine[i]) = aroundY((twistUp + turnMore) * kLean[i]) * aroundZ(side * kLean[i]) * aroundX(lean * kLean[i] + (i == 3 ? rad(-0.9f) * breath : 0.f));
    };
    bendSpine(0);
    rig.settleAll();
    const int chest = rig.bone("spine01"), skull = rig.bone("head");
    const Vec3 eyesAt = rig.follow(skull, (body_->heads[size_t(rig.bone("eye.L"))] + body_->heads[size_t(rig.bone("eye.R"))]) / 2);
    float lookYaw = 0, lookPitch = 0;
    Vec3 sight = facing.col(2) * 6 + eyesAt;  // punto al que van los ojos
    float aimed = 0;
    for (const Order& o : orders_) {
        if (t < o.at || (o.deed != Deed::LookAt && o.deed != Deed::LookAhead)) continue;
        const bool at = o.deed == Deed::LookAt;
        const float in = o.at <= 0 ? 1.f : ease((t - o.at) / 0.7), quick = o.at <= 0 ? 1.f : ease((t - o.at) / 0.24);
        float yaw = 0, pitch = 0;
        const Vec3 target = at ? o.point : Vec3(facing.col(2) * 6 + eyesAt);
        if (at) {
            const Vec3 d = facing.transpose() * (target - eyesAt);
            const float flat = std::max(Vec2(d.x(), d.z()).norm(), 0.05f);
            // Hacia los lados se acerca al tope poco a poco, y lo que está detrás no se puede mirar.
            const float towards = std::atan2(d.x(), d.z());
            yaw = rad(85) * std::tanh(towards / rad(85)) * (1 - ease((std::abs(towards) - rad(115)) / rad(60)));
            pitch = std::clamp(std::atan2(d.y(), flat), rad(-50), rad(40));
        }
        lookYaw = mix(lookYaw, yaw, in), lookPitch = mix(lookPitch, pitch, in);
        sight = mix(sight, target, quick);
        aimed = mix(aimed, at ? 1.f : 0.f, in);
    }
    const float wide = std::max(std::abs(lookYaw) - rad(35), 0.f) * (lookYaw < 0 ? -1.f : 1.f);
    bendSpine(wide * 0.7f);
    // La cabeza compensa lo que se mueve el tronco: los ojos no se van con cada paso.
    const float yawLeft = lookYaw * 0.86f - wide * 0.7f - twistUp * 0.8f + headYaw, pitchLeft = headPitch - lookPitch * 0.72f - lean * 0.75f;
    constexpr const char* kNeck[] = {"neck01", "neck02", "neck03", "head"};
    constexpr float kTurn[] = {0.16f, 0.2f, 0.2f, 0.44f};
    for (size_t i = 0; i < 4; ++i) rig.local(kNeck[i]) = aroundY(yawLeft * kTurn[i]) * aroundZ((headTilt - side * 0.8f) * kTurn[i]) * aroundX(pitchLeft * kTurn[i]);
    rig.settleAll();

    // Ojos: van al punto, con saltitos, y los párpados los siguen.
    float down = 0;
    {
        const double beat = t * 1.1 + 500, k = std::floor(beat);
        const auto jump = [&](double at, uint64_t axis) { return float(Random(seed_ + 900 + axis, uint64_t(int64_t(at))).unit() * 2 - 1); };
        const float moved = ease((beat - k) / 0.06);
        const float size = mix(rad(2.2f), rad(1.0f), aimed);
        const float jumpYaw = size * mix(jump(k - 1, 0), jump(k, 0), moved), jumpPitch = 0.6f * size * mix(jump(k - 1, 1), jump(k, 1), moved);
        for (const char* name : {"eye.L", "eye.R"}) {
            const int eye = rig.bone(name);
            const Vec3 d = (rig.turn(skull).transpose() * (sight - rig.follow(skull, body_->heads[size_t(eye)]))).normalized();
            const float yaw = std::clamp(std::atan2(d.x(), std::max(d.z(), 0.1f)), rad(-33), rad(33)) + jumpYaw;
            const float pitch = std::clamp(std::asin(std::clamp(d.y(), -1.f, 1.f)), rad(-28), rad(22)) + jumpPitch;
            rig.local(name) = aroundY(yaw) * aroundX(-pitch);
            down += -pitch / 2;
        }
    }
    float lids = std::clamp(down / rad(28), -0.6f, 1.f) * 0.42f;
    // Parpadeo cada pocos segundos.
    {
        const double every = 3.4, x = t / every + 100, k = std::floor(x);
        for (double at : {k - 1, k}) {
            const double when = (at - 100 + 0.8 * Random(seed_ + 700, uint64_t(int64_t(at))).unit()) * every;
            lids = std::max(lids, float(ease((t - when) / 0.075) * (1 - ease((t - when - 0.09) / 0.16))));
        }
    }
    face.both("UpperLidClosed", std::max(lids, 0.f));
    face.both("UpperLidOpen", std::max(-lids, 0.f));
    face.both("LowerLidUp", 0.12f * std::max(lids, 0.f));
    speak(face, mouth);
    for (size_t b = 0; b < library.bones.size(); ++b)
        if (face.turn(b).squaredNorm() > 0 && !library.bones[b].name.starts_with("eye.") && !library.bones[b].name.starts_with("neck") && library.bones[b].name != "head")
            rig.local(library.bones[b].name) = turned(face.turn(b));

    // --- Piernas ---
    rig.settleAll();
    for (int f = 0; f < 2; ++f) {
        const std::string end = f == 0 ? ".L" : ".R";
        const Vec3 hip = rig.place(hips[f]);
        // La rodilla mira hacia donde va la cadera, algo vuelta hacia el pie. Con el seno
        // no hay salto aunque el pie apunte al lado contrario en un cambio de sentido.
        const Vec3 front = pelvisTurn.col(2);
        const float toFoot = s.feet[f].heading - std::atan2(front.x(), front.z());
        const Vec3 pole = aroundY(0.5f * std::sin(toFoot)) * (front + pelvisTurn.col(0) * ((f == 0 ? 1.f : -1.f) * (0.025f + 0.05f * sit)));
        const Vec3 restHead = body_->heads[size_t(hips[f])], restKnee = body_->heads[size_t(knees[f])], restAnkle = body_->heads[size_t(feet[f])];
        const Vec3 restHinge = Vec3::UnitZ().cross(restAnkle - restHead);
        // Se dobla como una bisagra de lado a lado: así también vale con el pie muy atrás o muy adelante.
        const Vec3 fold = (ankles[f] - hip).cross(Vec3::UnitY().cross(pole));
        const Bent leg = bent(hip, ankles[f], m.thigh, m.shin, fold);
        rig.aim(hips[f], frame(leg.first, leg.hinge) * frame(restKnee - restHead, restHinge).transpose());
        rig.settle(rig.bone("upperleg02" + end));
        // Lo poco que falta para llegar lo pone la pierna, que se alarga unos milímetros.
        const float longer = std::max((ankles[f] - hip).norm() / eased((ankles[f] - hip).norm(), reach), 1.f);
        rig.aim(knees[f], frame(leg.second, leg.hinge) * frame(restAnkle - restKnee, restHinge).transpose());
        rig.put(knees[f], hip + leg.first * (m.thigh * longer));
        rig.settle(rig.bone("lowerleg02" + end));
        rig.aim(feet[f], soles[f]);
        rig.put(feet[f], ankles[f]);
        for (int toe = 1; toe <= 5; ++toe) rig.local("toe" + std::to_string(toe) + "-1" + end) = aroundX(-s.feet[f].toes);
    }

    // --- Brazos ---
    const float arm = m.upperArm + m.foreArm;
    const Mat3 chestFacing = aroundY(s.heading + (twistUp + wide * 0.7f) * 0.9f);
    std::vector<const Order*> gestures;
    for (const Order& o : orders_)
        if (usesArms(o.deed) && t >= o.at) gestures.push_back(&o);
    const Vec3 waist = (rig.place(hips[0]) + rig.place(hips[1])) / 2, neck = (rig.place(rig.bone("upperarm01.L")) + rig.place(rig.bone("upperarm01.R"))) / 2;
    const std::array<Core, 4> cores{Core(rig.place(hips[0]), rig.place(knees[0]), rig.mesh(body_->solid[0])), Core(rig.place(hips[1]), rig.place(knees[1]), rig.mesh(body_->solid[1])),
                                    Core(waist - (neck - waist) * 0.35f, neck, rig.mesh(body_->solid[2])), Core(neck, (rig.place(knees[0]) + rig.place(knees[1])) / 2, rig.mesh(body_->solid[3]))};
    for (int f = 0; f < 2; ++f) {
        const std::string end = f == 0 ? ".L" : ".R";
        const float out = f == 0 ? 1.f : -1.f;  // hacia fuera del cuerpo, en X
        const int shoulder = rig.bone("upperarm01" + end), elbow = rig.bone("lowerarm01" + end), wrist = rig.bone("wrist" + end);
        const Vec3 restShoulder = body_->heads[size_t(shoulder)], restElbow = body_->heads[size_t(elbow)], restWrist = body_->heads[size_t(wrist)];
        const float room = (std::max(m.hipSide, std::min(m.skirtSide, m.hipSide + 0.06f)) + 0.035f - std::abs(restShoulder.x())) / arm;  // para que la mano no entre en la cadera
        const auto measured = [&](const Vec3& world) {  // de un punto del mundo a la medida de los gestos
            Vec3 v = chestFacing.transpose() * (world - rig.place(shoulder)) / arm;
            v.x() *= out;
            return v;
        };

        // En reposo cuelgan; al andar se balancean al contrario que las piernas.
        Arm goal;
        const float swingBack = -out * stride;
        {
            const float angle = rad(5) + rad(21) * swingBack + rad(1.5f) * wander(30 + uint64_t(f), 0.3), bend = 0.975f - 0.05f * std::max(swingBack, 0.f);
            // Al andar pasan algo más abiertas, para salvar el muslo que viene.
            goal.wrist = Vec3(std::max(0.12f, room) + 0.07f * (1 - still), -std::cos(angle) * bend, std::sin(angle) * bend + 0.03f);
            goal.fingers = Vec3(-0.05f, -std::cos(angle), std::sin(angle) + 0.12f);
            goal.elbow = Vec3(0.45f, 0, -1);
            Arm running;
            running.wrist = Vec3(-0.02f, -0.42f + 0.16f * swingBack, 0.36f + 0.26f * swingBack);
            running.elbow = Vec3(0.35f, -0.3f, -1);
            running.fingers = Vec3(-0.35f, 0.25f, 1);
            running.palm = Vec3(-1, 0, -0.2f);
            running.curl = 0.75f, running.index = 0.7f, running.thumb = 0.4f;
            goal = mix(goal, running, s.run);
            if (sit > 0) {
                const Vec3 hip = rig.place(hips[f]), knee = rig.place(knees[f]);
                Arm resting;
                // Cada persona a su manera, y nunca las dos manos iguales: una más adelantada, o una sobre otra.
                Random manner(mix64(seed_ + 0x5ea7), 0);
                const bool folded = manner.unit() < 0.5;
                const float lead = manner.unit() < 0.5 ? 1.f : -1.f;
                if (folded) {
                    const bool over = lead * out > 0;
                    resting.wrist = measured((rig.place(hips[0]) + rig.place(hips[1]) + rig.place(knees[0]) * 0.72f + rig.place(knees[1]) * 0.72f) / 3.44f + Vec3(0, m.lap + (over ? 0.075f : 0.035f), 0) + left * (out * (over ? 0.075f : 0.10f)));
                    resting.elbow = Vec3(0.55f, -0.5f, -1);
                    resting.fingers = Vec3(-1, -0.20f, over ? 0.75f : 0.95f);
                    resting.palm = Vec3(over ? -0.25f : 0.35f, -1, -0.1f);
                    resting.curl = 0.42f, resting.index = 0.34f, resting.thumb = 0.15f;
                } else {
                    resting.wrist = measured(mix(hip, knee, 0.45f + 0.10f * lead * out) + Vec3(0, m.lap + 0.03f, 0));
                    resting.elbow = Vec3(0.60f, -0.3f, -1);
                    resting.fingers = Vec3(-0.30f, -0.16f, 1);
                    resting.palm = Vec3(-0.30f, -1, -0.12f);
                    resting.curl = 0.30f + 0.08f * lead * out, resting.index = 0.20f, resting.thumb = 0.05f;
                }
                goal = mix(goal, resting, sit);
            }
        }
        goal.shrug = bearing.shoulders + rad(0.7f) * breath;
        // Al hablar las manos se despegan un poco.
        goal.wrist += loud * Vec3(0.02f, 0.035f + 0.03f * wander(32 + uint64_t(f), 1.1), 0.06f + 0.04f * wander(34 + uint64_t(f), 0.9));

        for (size_t i = 0; i < gestures.size(); ++i) {
            const Order& o = *gestures[i];
            const double since = t - o.at;
            Arm g = goal;
            double lasts = 1e9;
            bool mine = true;
            switch (o.deed) {
                case Deed::Wave: {
                    lasts = 2.4;
                    mine = f == 1;
                    const float sway = float(std::sin(2 * kPi * 1.7 * since));
                    g.wrist = Vec3(0.34f + 0.07f * sway, 0.10f, 0.36f);
                    g.elbow = Vec3(0.6f, -1, -0.15f);
                    g.fingers = Vec3(0.05f + 0.34f * sway, 1, 0.05f);
                    g.palm = Vec3(-0.1f, 0.05f, 1);
                    g.curl = 0.06f, g.index = 0.05f, g.thumb = -0.05f, g.tuck = 0.1f;
                    break;
                }
                case Deed::Point: {
                    lasts = 2.4;
                    const Aim& aim = aims_[size_t(&o - orders_.data())];
                    lasts = aim.lasts;
                    mine = (f == 0) == aim.left;
                    Vec3 d = measured(o.point);
                    const float away = d.norm();
                    d = away > 1e-3f ? Vec3(d / away) : Vec3(Vec3::UnitZ());
                    d = Vec3(std::max(d.x(), -0.55f), d.y(), std::max(d.z(), 0.25f)).normalized();
                    g.wrist = d * 0.93f;
                    g.elbow = Vec3(0.5f, -1, -0.3f);
                    g.fingers = d;
                    g.palm = Vec3(-0.45f, -1, 0);
                    g.curl = 1.4f, g.index = 0.03f, g.thumb = 0.55f, g.tuck = 0.6f;
                    break;
                }
                case Deed::Shrug:
                    lasts = 1.5;
                    g.wrist = Vec3(0.33f, -0.50f, 0.42f);
                    g.elbow = Vec3(0.35f, -1, -0.8f);
                    g.fingers = Vec3(0.65f, 0.12f, 1);
                    g.palm = Vec3(0.1f, 1, 0.1f);
                    g.curl = 0.14f, g.index = 0.08f, g.thumb = 0, g.tuck = 0.2f;
                    g.shrug += rad(15);
                    break;
                case Deed::Think: {
                    const Vec3 chin = rig.follow(skull, body_->heads[size_t(skull)] + m.chin);
                    if (f == 1) {
                        const Vec3 c = measured(chin);
                        g.wrist = c + Vec3(0.09f, -0.225f, 0.075f);
                        g.elbow = Vec3(0.15f, -1, 0.1f);
                        g.fingers = Vec3(-0.35f, 1, -0.15f);
                        g.palm = Vec3(-0.35f, -0.1f, -1);
                        g.curl = 0.85f, g.index = 0.45f, g.thumb = 0, g.tuck = 0.1f;
                    } else {
                        g.wrist = Vec3(-0.44f, -0.62f, (m.bellyFront + 0.075f) / arm);
                        g.elbow = Vec3(0.8f, -0.6f, -0.5f);
                        g.fingers = Vec3(-1, 0.12f, 0.05f);
                        g.palm = Vec3(0, 0.25f, -1);
                        g.curl = 0.32f;
                    }
                    break;
                }
                case Deed::CrossArms: {
                    // Un antebrazo por delante del otro.
                    const float front = (std::max(m.bellyFront, m.chestFront) + (f == 0 ? 0.045f : 0.095f)) / arm;
                    g.wrist = Vec3(f == 0 ? -0.36f : -0.40f, f == 0 ? -0.50f : -0.44f, front);
                    g.elbow = Vec3(0.75f, -1, -0.1f);
                    g.fingers = Vec3(-1, f == 0 ? -0.10f : 0.22f, f == 0 ? -0.05f : -0.30f);
                    g.palm = Vec3(f == 0 ? 0.f : -0.25f, 0.1f, -1);
                    g.curl = 0.38f, g.index = 0.34f, g.thumb = 0.1f;
                    break;
                }
                case Deed::Talk:
                    lasts = kTalk;
                    g = talking(goal, f, since, seed_ + i, sit);
                    break;
                default: g = goal; break;  // brazos sueltos
            }
            if (o.lasts > 0 && o.deed != Deed::Point) lasts = o.lasts;
            float k = o.at <= 0 ? 1.f : ease(since / 0.75);
            if (i + 1 < gestures.size()) lasts = std::min(lasts, gestures[i + 1]->at + 0.75 - o.at);
            k *= 1 - ease((since - lasts) / 0.8);
            if (mine && k > 0) goal = mix(goal, g, k);
        }

        // Hombro: acompaña al brazo cuando sube.
        const auto outward = [&](const Vec3& v) { return Vec3(chestFacing * Vec3(v.x() * out, v.y(), v.z())); };
        const Vec3 aim = outward(goal.wrist).normalized();
        const Mat3 fromChest = rig.turn(chest);
        const Mat3 lifted = swing(fromChest * (restWrist - restShoulder).normalized(), aim);
        const float raise = std::max(0.f, aim.y() + 0.45f);
        rig.local("clavicle" + end) = aroundZ(out * (goal.shrug + rad(13) * raise)) * aroundY(-out * rad(10) * std::max(0.f, goal.wrist.z() - 0.25f));
        rig.settle(rig.bone("clavicle" + end));
        rig.aim(rig.bone("shoulder01" + end), part(lifted, 0.22f) * rig.turn(rig.bone("clavicle" + end)));
        const int second = rig.bone("upperarm02" + end), low = rig.bone("lowerarm02" + end);
        rig.settle(shoulder);
        const Vec3 at = rig.place(shoulder);
        // La mano no atraviesa los muslos ni el cuerpo: se aparta lo justo por donde está más cerca de salir.
        Vec3 target = at + outward(goal.wrist) * arm;
        // La mano no depende de dónde acabe la muñeca: se coloca antes, con los dedos doblados.
        const int middleFinger = rig.bone("finger3-1" + end);
        const Vec3 along = (body_->heads[size_t(middleFinger)] - restWrist).normalized();
        const Vec3 across = body_->heads[size_t(rig.bone("finger2-1" + end))] - body_->heads[size_t(rig.bone("finger5-1" + end))];
        Vec3 palmRest = along.cross(across) * out;
        const Mat3 hand = frame(outward(goal.fingers), beside(outward(goal.fingers), outward(goal.palm), outward(Vec3(-0.6f, -0.3f, -1)))) * frame(along, palmRest).transpose();
        palmRest = (palmRest - along * along.dot(palmRest)).normalized();
        const Vec3 closing = along.cross(palmRest);
        const Vec3 thumbWay = body_->tails[size_t(rig.bone("finger1-3" + end))] - body_->heads[size_t(rig.bone("finger1-1" + end))];
        const Vec3 thumbAxis = thumbWay.cross(palmRest - across.normalized() * 0.8f).normalized();
        std::array<std::array<Mat3, 3>, 5> bends;
        for (int j = 0; j < 3; ++j) bends[0][size_t(j)] = Mat3((j == 0 ? around(thumbWay.cross(along).normalized(), goal.tuck) : Mat3(Mat3::Identity())) * around(thumbAxis, goal.thumb * (j == 0 ? 0.6f : 1.f)));
        for (int finger = 2; finger <= 5; ++finger) {
            const float curl = (finger == 2 ? goal.index : goal.curl * (0.9f + 0.09f * float(finger - 2))) + rad(1.5f) * wander(60 + uint64_t(finger + 8 * f), 0.35);
            constexpr float kShare[] = {0.95f, 1.1f, 0.75f};
            for (int j = 0; j < 3; ++j) bends[size_t(finger) - 1][size_t(j)] = around(closing, curl * kShare[j]);
        }
        // Puntos de la mano por los que no puede entrar nada, contados desde la muñeca.
        std::vector<Vec3> palmPoints{hand * along * -0.03f, hand * along * 0.03f};
        for (int finger = 1; finger <= 5; ++finger) {
            Mat3 pointing = hand;
            Vec3 before = restWrist, spot = Vec3::Zero();
            for (int j = 0; j < 3; ++j) {
                const size_t b = size_t(rig.bone("finger" + std::to_string(finger) + "-" + std::to_string(j + 1) + end));
                spot += pointing * (body_->heads[b] - before);
                before = body_->heads[b];
                pointing = pointing * bends[size_t(finger) - 1][size_t(j)];
                palmPoints.push_back(spot);
                if (j == 2) palmPoints.push_back(spot + pointing * (body_->tails[b] - before));
            }
        }
        const float overCloth = m.skirtSide > 0 ? mix(0.013f, 0.048f, sit) : 0.013f;  // encima de la falda, no debajo
        for (int pass = 0; pass < 5; ++pass) {
            // Donde de verdad llega el brazo.
            const Vec3 line = target - at;
            target = at + line.normalized() * eased(line.norm(), arm);
            // De la pierna de su lado se sale hacia fuera, nunca entre las dos.
            for (const Vec3& q : palmPoints)
                for (size_t c = 0; c < cores.size(); ++c) target += cores[c].exit(target + q, c == 3 ? overCloth - 0.5f * sit : overCloth, int(c) == f ? Vec3(left * out) : Vec3(Vec3::Zero()));  // al sentarse, la falda deja de abultar poco a poco
        }
        const Bent joint = bent(at, target, m.upperArm, m.foreArm, beside(target - at, outward(goal.elbow), outward(Vec3(1, 0.1f, 0))));
        const Vec3 upRest = (restElbow - restShoulder).normalized(), lowRest = (restWrist - restElbow).normalized(), restHinge = upRest.cross(lowRest);
        const Mat3 upper = frame(joint.first, joint.hinge) * frame(upRest, restHinge).transpose();
        const Mat3 lower = frame(joint.second, joint.hinge) * frame(lowRest, restHinge).transpose();
        // El giro del brazo sobre sí mismo se reparte: ni el hombro ni la muñeca se estrangulan.
        const Mat3 parent = rig.turn(rig.bone("shoulder01" + end)), swung = swing(parent * upRest, joint.first) * parent;
        rig.aim(shoulder, swung * around(upRest, twist(swung.transpose() * upper, upRest) * 0.5f));
        rig.aim(second, upper);
        const float rolled = twist(lower.transpose() * hand, lowRest);
        rig.aim(elbow, lower * around(lowRest, rolled * 0.2f));
        rig.aim(low, lower * around(lowRest, rolled * 0.65f));
        rig.aim(wrist, hand);
        for (int finger = 1; finger <= 5; ++finger)
            for (int j = 0; j < 3; ++j) rig.local("finger" + std::to_string(finger) + "-" + std::to_string(j + 1) + end) = bends[size_t(finger) - 1][size_t(j)];
    }
    rig.settleAll();
    std::vector<Vec3> out = rig.mesh();
    // La piel de la barbilla tapa siempre el interior de la boca.
    {
        const Vec3 front = rig.turn(skull).col(2);
        for (const Body::Covered& c : body_->covered) {
            const Vec3 over = out[size_t(c.skin[0])] * c.blend[0] + out[size_t(c.skin[1])] * c.blend[1] + out[size_t(c.skin[2])] * c.blend[2];
            Vec3& p = out[size_t(c.point)];
            const float missing = c.behind - front.dot(over - p);
            if (missing > 0) p -= front * missing;
        }
    }
    // Los muslos y las rodillas empujan la falda desde dentro.
    if (body_->skirtTo > body_->skirtFrom) {
        const float thickest = m.lap * 1.03f;
        std::vector<Vec3> touching;
        for (const std::string end : {".L", ".R"}) {
            const Vec3 wrist = rig.place(rig.bone("wrist" + end));
            touching.push_back(wrist);
            for (int finger = 1; finger <= 5; ++finger) {
                const Vec3 knuckle = rig.place(rig.bone("finger" + std::to_string(finger) + "-1" + end)), tip = rig.place(rig.bone("finger" + std::to_string(finger) + "-3" + end));
                touching.insert(touching.end(), {Vec3((wrist + knuckle) / 2), knuckle, Vec3((knuckle + tip) / 2), tip, Vec3(tip + (tip - knuckle) * 0.4f)});
            }
        }
        parallelFor(size_t(body_->skirtTo - body_->skirtFrom), 512, [&](size_t i) {
            Vec3& p = out[size_t(body_->skirtFrom) + i];
            const Vec3 before = p;
            for (int f = 0; f < 2; ++f) {
                const Vec3 joints[3] = {rig.place(hips[f]), rig.place(knees[f]), rig.place(feet[f])};
                const float thick[3] = {m.lap * 1.03f, m.lap * 0.78f, m.lap * 0.45f};
                for (int k = 0; k < 2; ++k) {
                    const Vec3 bone = joints[k + 1] - joints[k];
                    const float at = std::clamp((p - joints[k]).dot(bone) / bone.squaredNorm(), 0.f, 1.f);
                    const Vec3 off = p - (joints[k] + bone * at);
                    const float away = off.norm(), needed = mix(thick[k], thick[k + 1], at) + 0.012f;
                    if (away < needed && away > 1e-5f) p += off * ((needed - away) / away);
                }
            }
            // Sentada, la tela cae sobre el regazo en vez de quedarse tirante de la cintura a las rodillas.
            if (sit > 0) {
                const Vec3 from = (rig.place(hips[0]) + rig.place(hips[1])) / 2, bone = (rig.place(knees[0]) + rig.place(knees[1])) / 2 - from;
                const float at = (p - from).dot(bone) / bone.squaredNorm();
                const float top = from.y() + bone.y() * std::clamp(at, 0.f, 1.1f) + mix(thickest, thickest * 0.78f, std::clamp(at, 0.f, 1.f)) + 0.016f;
                if (p.y() > top) p.y() = mix(p.y(), top, sit * ease((at - 0.05f) / 0.25f));
            }
            // Y las manos, apoyadas, la aplastan: van siempre por encima de la tela.
            if (sit > 0)
                for (const Vec3& hand : touching) {
                    const float aside = Vec2(p.x() - hand.x(), p.z() - hand.z()).norm(), most = hand.y() - 0.024f;
                    if (aside < 0.12f && p.y() > most) p.y() = mix(p.y(), most, sit * (1 - ease((aside - 0.03f) / 0.09f)));
                }
            // La cinturilla se queda en su sitio.
            const float below = body_->heads[0].y() - body_->rest.positions()[size_t(body_->skirtFrom) + i].y();
            p = mix(before, p, std::clamp(below / (0.06f * tall) - 0.6f, 0.f, 1.f));
        });
    }
    return out;
}

}  // namespace ff::people
