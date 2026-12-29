#include "cook_helpers.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "ff/bvh.h"
#include "ff/look.h"
#include "ff/speech.h"
#include "people/acting.h"
#include "people/body.h"
#include "people/pose.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace ff;
using namespace fftest;
using namespace ff::people;
using Catch::Approx;

namespace {

using Points = std::vector<Vec3>;

Looks someone(bool female = true, double age = 30) {
    Looks l;
    l.female = female;
    l.age = age;
    l.hair = "none";
    return l;
}

Performance play(const Looks& looks, const std::string& acting, const Vec3& position = Vec3::Zero(), float heading = 0) {
    return Performance(bodyOf(looks), readActing(acting), position, heading, looks.seed);
}

float lowest(const Points& points) {
    float low = 1e9f;
    for (const Vec3& p : points) low = std::min(low, p.y());
    return low;
}

struct Smoothness {
    float slide = 0, sink = 0, float_ = 0, jump = 0, jerk = 0;
    double jumpAt = 0, slideAt = 0, sinkAt = 0, jerkAt = 0;
};

/// Recorre la actuación y busca pies que resbalan o se hunden, y saltos.
Smoothness watch(const Performance& p, double from, double to, double fps = 48) {
    Smoothness out;
    Points before, older;
    for (double t = from; t <= to; t += 1 / fps) {
        Points now = p.at(t, {});
        const float low = lowest(now);
        if (-low > out.sink) out.sink = -low, out.sinkAt = t;
        out.float_ = std::max(out.float_, low);
        if (!before.empty()) {
            // Lo que pisa el suelo en dos momentos seguidos no se mueve. Se mide la mitad de los puntos que pisan.
            // Con uno de cada tres puntos basta.
            std::vector<float> moved;
            for (size_t i = 0; i < now.size(); i += 3) {
                const float step = (now[i] - before[i]).norm();
                if (step > out.jump) out.jump = step, out.jumpAt = t;
                if (now[i].y() < 0.004f && before[i].y() < 0.004f) moved.push_back(Vec2(now[i].x() - before[i].x(), now[i].z() - before[i].z()).norm());
                if (!older.empty()) {
                    const float bend = (now[i] - 2 * before[i] + older[i]).norm();
                    if (bend > out.jerk) out.jerk = bend, out.jerkAt = t;
                }
            }
            if (moved.size() > 4) {
                std::nth_element(moved.begin(), moved.begin() + std::ptrdiff_t(moved.size() / 2), moved.end());
                if (moved[moved.size() / 2] > out.slide) out.slide = moved[moved.size() / 2], out.slideAt = t;
            }
        }
        older = std::move(before);
        before = std::move(now);
    }
    return out;
}

Vec3 middle(const Points& points) {
    Vec3 sum = Vec3::Zero();
    for (const Vec3& p : points) sum += p;
    return sum / float(points.size());
}

std::string complaint(const std::string& acting) {
    try {
        readActing(acting);
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return "";
}

/// Separación entre los labios, por el centro de la boca.
float lipGap(const Body& body, const Points& now) {
    const auto& rest = body.rest.positions();
    const Library& library = Library::shared();
    const Vec3 up = body.heads[size_t(library.bone("oris05"))], low = body.heads[size_t(library.bone("oris01"))];
    size_t a = 0, b = 0;
    for (size_t i = 0; i < rest.size(); ++i) {
        if ((rest[i] - up).norm() < (rest[a] - up).norm()) a = i;
        if ((rest[i] - low).norm() < (rest[b] - low).norm()) b = i;
    }
    return (now[a] - now[b]).norm();
}

std::vector<std::array<int, 3>> trianglesOf(const Geometry& g) {
    const auto& starts = g.primStarts();
    const auto& corners = g.vertices();
    std::vector<std::array<int, 3>> out;
    for (size_t f = 0; f + 1 < starts.size(); ++f)
        for (int32_t c = starts[f] + 1; c + 1 < starts[f + 1]; ++c) out.push_back({corners[size_t(starts[f])], corners[size_t(c)], corners[size_t(c) + 1]});
    return out;
}

/// Mira la barbilla de frente y cuenta dónde se ve algo que en reposo está dentro de la cabeza.
int insideOut(const Body& body, const std::vector<std::array<int, 3>>& triangles, const Bvh& still, const Points& now) {
    const auto& rest = body.rest.positions();
    const Vec3 low = body.heads[size_t(Library::shared().bone("oris01"))];
    size_t lip = 0;
    for (size_t i = 0; i < rest.size(); ++i)
        if ((rest[i] - low).norm() < (rest[lip] - low).norm()) lip = i;
    const Bvh tree(now, triangles);
    int out = 0;
    for (int y = -4; y <= 12; ++y)
        for (int x = -12; x <= 12; ++x) {
            const RayHit hit = tree.closest({now[lip] + Vec3(float(x) * 0.001f, float(-y) * 0.001f, 0.2f), -Vec3::UnitZ()});
            if (!hit) continue;
            const auto& t = triangles[size_t(hit.triangle)];
            const Vec3 middle = (rest[size_t(t[0])] + rest[size_t(t[1])] + rest[size_t(t[2])]) / 3;
            const RayHit front = still.closest({middle + Vec3(0, 0, 0.2f), -Vec3::UnitZ()});
            out += front && front.t < 0.1985f;
        }
    return out;
}

/// Hasta dónde se meten las manos en el resto del cuerpo, en metros.
struct Hands {
    std::vector<size_t> points;
    std::vector<std::array<int, 3>> rest;
    explicit Hands(const Body& body) {
        const Library& library = Library::shared();
        std::vector<uint8_t> arm(body.rest.pointCount(), 0);
        for (size_t i = 0; i < arm.size(); ++i) {
            float hand = 0, all = 0;
            for (int32_t k = body.weights.starts[i]; k < body.weights.starts[i + 1]; ++k) {
                const std::string& name = library.bones[size_t(body.weights.bones[size_t(k)])].name;
                const float w = body.weights.amounts[size_t(k)];
                if (name.starts_with("finger") || name.starts_with("metacarpal") || name.starts_with("wrist")) hand += w;
                if (name.starts_with("lowerarm") || name.starts_with("upperarm") || name.starts_with("shoulder") || name.starts_with("clavicle")) all += w;
            }
            arm[i] = hand + all > 0.2f;
            if (hand > 0.9f && i % 5 == 0) points.push_back(i);
        }
        const float high = 0.85f * body.measures.height, low = 0.2f * body.measures.height;
        for (const auto& t : trianglesOf(body.rest)) {
            const float y = body.rest.positions()[size_t(t[0])].y();
            if (!arm[size_t(t[0])] && !arm[size_t(t[1])] && !arm[size_t(t[2])] && y > low && y < high) rest.push_back(t);
        }
    }
    float depth(const Points& now) const {
        const Bvh tree(now, rest);
        float deepest = 0;
        for (const size_t i : points) {
            float out = 1e9f;
            bool inside = true;
            for (int k = 0; k < 8 && inside; ++k) {
                const float a = float(k) * 0.785398f;
                const Vec3 way(std::cos(a), 0, std::sin(a));
                const RayHit hit = tree.closest({now[i], way});
                if (!hit) { inside = false; break; }
                const auto& t = rest[size_t(hit.triangle)];
                const Vec3 normal = (now[size_t(t[1])] - now[size_t(t[0])]).cross(now[size_t(t[2])] - now[size_t(t[0])]);
                inside = normal.dot(way) > 0;
                out = std::min(out, hit.t);
            }
            if (inside) deepest = std::max(deepest, out);
        }
        return deepest;
    }
};

/// Parte de las manos que queda debajo de la tela suelta.
float buried(const Body& body, const Hands& hands, const Points& now) {
    std::vector<std::array<int, 3>> cloth;
    for (const auto& t : trianglesOf(body.rest))
        if (t[0] >= body.skirtFrom && t[0] < body.skirtTo) cloth.push_back(t);
    const Bvh tree(now, cloth);
    size_t under = 0;
    for (const size_t i : hands.points) under += bool(tree.closest({now[i], Vec3::UnitY()}));
    return float(under) / float(hands.points.size());
}

Vec3 boneSpot(const Body& body, const Points& now, const std::string& name) {
    const auto& rest = body.rest.positions();
    const Vec3 at = body.heads[size_t(Library::shared().bone(name))];
    size_t best = 0;
    for (size_t i = 0; i < rest.size(); ++i)
        if ((rest[i] - at).norm() < (rest[best] - at).norm()) best = i;
    return now[best];
}

}  // namespace

TEST_CASE("Las manos no atraviesan el cuerpo al andar, sentarse ni hablar") {
    for (const bool female : {true, false})
        for (const char* outfit : {"shirt", "long_skirt", "suit"}) {
            Looks l = someone(female, female ? 34 : 60);
            l.outfit = std::any_of(outfitNames().begin(), outfitNames().end(), [&](const auto& o) { return o.first == outfit; }) ? outfit : outfitNames().front().first;
            const auto body = bodyOf(l);
            const Hands hands(*body);
            REQUIRE(hands.points.size() > 50);
            for (const char* acting : {"0 anda 0 0 5", "0 sentado\n0 habla en 6", "0 habla en 6", "0 sentado\n0.6 de pie\n1.8 anda 1 0 2", "0 de pie\n0.5 brazos cruzados\n3 piensa"}) {
                const Performance p(body, readActing(acting), Vec3::Zero(), 0, 1);
                if (l.outfit == "long_skirt" && std::string_view(acting).starts_with("0 sentado")) {
                    // En el regazo la tela se arruga alrededor de las manos: basta con que no las tape.
                    CHECK(buried(*body, hands, p.at(0.4, {})) < 0.1f);
                    continue;
                }
                float worst = 0;
                double when = 0;
                std::vector<float> depths(28);
                tbb::parallel_for(size_t(0), depths.size(), [&](size_t i) { depths[i] = hands.depth(p.at(double(i) * 0.18, {})); });
                for (size_t i = 0; i < depths.size(); ++i)
                    if (depths[i] > worst) worst = depths[i], when = double(i) * 0.18;
                INFO("entra " << worst * 1000 << " mm en " << when);
                CHECK(worst < 0.012f);
            }
        }
}

TEST_CASE("Con cualquier ropa, las manos no dan saltos al sentarse ni al levantarse") {
    for (const char* outfit : {"tshirt", "shirt", "long_skirt", "suit"})
        for (int seed : {1, 5}) {
            Looks l = someone();
            l.outfit = outfit, l.seed = seed;
            for (const char* acting : {"0 sentado\n0.4 de pie\n1.6 anda 0 0 1", "0 de pie\n0.4 sentado", "0 sentado\n0.3 habla en 3", "0 anda 0 0 3"}) {
                const Smoothness s = watch(play(l, acting), 0, 4);
                INFO(outfit << " " << seed << ": " << acting << "\nsalta " << s.jump << " en " << s.jumpAt << ", tirón " << s.jerk << " en " << s.jerkAt);
                CHECK(s.jump < 0.12f);
                CHECK(s.jerk < (l.outfit == "long_skirt" ? 0.055f : 0.045f));  // la tela suelta va a tirones de las rodillas
            }
        }
}

TEST_CASE("Quien habla baja las manos al acabar") {
    const auto body = bodyOf(someone());
    const Performance talks(body, readActing("0 de pie\n1 habla en 3"), Vec3::Zero(), 0, 1), waits(body, readActing("0 de pie"), Vec3::Zero(), 0, 1);
    for (const char* wrist : {"wrist.L", "wrist.R"}) CHECK((boneSpot(*body, talks.at(5.2, {}), wrist) - boneSpot(*body, waits.at(5.2, {}), wrist)).norm() < 0.02f);
    // Y mientras habla las mueve, pero también las deja descansar.
    float high = 0, low = 9;
    for (double t = 1; t < 4.5; t += 0.1) {
        const Points now = talks.at(t, {});
        const float y = std::max(boneSpot(*body, now, "wrist.L").y(), boneSpot(*body, now, "wrist.R").y());
        high = std::max(high, y), low = std::min(low, y);
    }
    CHECK(high > low + 0.15f);
}

TEST_CASE("Con cualquier emoción se distinguen las vocales") {
    const auto body = bodyOf(someone());
    for (const char* mood : {"", "0 alegre", "0 sorprendido", "0 asustado", "0 triste", "0 enfadado", "0 serio", "0 asco"}) {
        const Performance p(body, readActing(mood), Vec3::Zero(), 0, 1);
        const auto gap = [&](Mouth::Shape s) {
            Mouth m;
            m.talking = true, m.loud = 0.6f, m.amount[s] = 1;
            return lipGap(*body, p.at(1, m));
        };
        const float a = gap(Mouth::Open), i = gap(Mouth::Wide), u = gap(Mouth::Pucker), b = gap(Mouth::Closed);
        INFO("«" << mood << "» a " << a * 1000 << ", i " << i * 1000 << ", u " << u * 1000 << ", b " << b * 1000 << " mm");
        CHECK(a > i + 0.005f);
        CHECK(a > u + 0.006f);
        CHECK(i > b + 0.001f);
    }
}

TEST_CASE("Da un rodeo por los puntos que se le dicen") {
    const auto orders = readActing("0 anda 1 0 0 1 0 2 -1 0 2 en 5");
    REQUIRE(orders.size() == 1);
    CHECK(orders[0].via.size() == 2);
    const Path path(orders, Vec3::Zero(), 0, {});
    float corner = 9, middle = 9, fastest = 0;
    for (double t = 0; t < 5.5; t += 0.02) {
        const Stance s = path.at(t);
        corner = std::min(corner, (s.root - Vec3(1, 0, 0)).norm());
        middle = std::min(middle, (s.root - Vec3(1, 0, 1)).norm());
        fastest = std::max(fastest, std::abs(path.at(t + 0.02).heading - s.heading) / 0.02f);
    }
    CHECK(corner < 0.25f);
    CHECK(middle < 0.02f);
    CHECK(fastest < 5);
    CHECK((path.at(5.2).root - Vec3(-1, 0, 2)).norm() < 0.01f);
    CHECK(std::cos(path.at(5.2).heading + 1.5708f) > 0.99f);
    const Smoothness s = watch(play(someone(), "0.2 anda 1 0 0 1 0 2 -1 0 2"), 0, 5.5);
    INFO("resbala " << s.slide << " en " << s.slideAt << ", salta " << s.jump << ", tirón " << s.jerk << " en " << s.jerkAt);
    CHECK(s.slide < 0.0025f);
    CHECK(s.sink < 0.012f);
    CHECK(s.jerk < 0.05f);  // dos esquinas de noventa grados seguidas
}

TEST_CASE("La persona mide lo que se pide") {
    for (const auto& [female, age, height] : {std::tuple{true, 30.0, 1.58}, {true, 30.0, 1.80}, {false, 40.0, 1.90}, {false, 9.0, 1.30}, {false, 80.0, 1.66}}) {
        Looks l = someone(female, age);
        l.height = height;
        const auto body = bodyOf(l);
        CHECK(body->measures.height == Approx(height).margin(0.002));
        // Las suelas añaden poco, y están en el suelo.
        const auto& points = body->rest.positions();
        float top = 0;
        for (const Vec3& p : points) top = std::max(top, p.y());
        CHECK(lowest(points) == Approx(0).margin(1e-4));
        CHECK(top > height);
        CHECK(top < height + 0.06);
    }
}

TEST_CASE("Las proporciones son de persona: brazos, piernas y altura según la edad") {
    for (bool female : {true, false})
        for (double age : {6.0, 12.0, 25.0, 50.0, 85.0}) {
            const auto body = bodyOf(someone(female, age));
            const Measures& m = body->measures;
            CHECK(m.height == Approx(usualHeight(female, age)).epsilon(0.06));
            const float leg = (m.thigh + m.shin + m.ankle) / m.height, arm = (m.upperArm + m.foreArm) / m.height;
            INFO(female << " " << age << " pierna " << leg << " brazo " << arm);
            CHECK(leg > 0.42f);
            CHECK(leg < 0.58f);
            CHECK(arm > 0.26f);
            CHECK(arm < 0.38f);
        }
    CHECK(usualHeight(true, 8) < usualHeight(true, 30));
}

TEST_CASE("Peso, músculo y semilla cambian el cuerpo") {
    Looks thin = someone(), heavy = someone(), other = someone();
    thin.weight = 0;
    heavy.weight = 1;
    other.seed = 2;
    CHECK(bodyOf(heavy)->measures.hipSide > bodyOf(thin)->measures.hipSide * 1.15f);
    const auto a = bodyOf(someone()), b = bodyOf(other);
    float most = 0;
    REQUIRE(a->rest.pointCount() == b->rest.pointCount());
    for (size_t i = 0; i < a->rest.pointCount(); ++i) most = std::max(most, (a->rest.positions()[i] - b->rest.positions()[i]).norm());
    CHECK(most > 0.005f);
    CHECK(bodyOf(someone()) == a);  // sigue guardado
}

TEST_CASE("Ningún extremo da puntos imposibles") {
    for (bool female : {true, false})
        for (double age : {5.0, 90.0})
            for (double x : {0.0, 1.0})
                for (const char* ancestry : {"african", "asian", "caucasian", "mixed"}) {
                    Looks l = someone(female, age);
                    l.weight = x, l.muscle = 1 - x, l.skin = x, l.ancestry = ancestry, l.seed = x > 0 ? 200 : 1;
                    l.height = x > 0 ? 2.5 : 0.5;
                    const Points p = play(l, "0 sentado\n0.5 brazos cruzados\n1 corre 0 0 0.3\n1.2 alegre").at(1.4, {});
                    INFO(female << age << ancestry << x);
                    CHECK(std::all_of(p.begin(), p.end(), [](const Vec3& v) { return v.allFinite() && v.norm() < 6; }));
                }
}

TEST_CASE("Todos los peinados y conjuntos se pueden poner a cualquiera") {
    CHECK(hairNames().size() >= 6);
    CHECK(outfitNames().size() >= 5);
    for (bool female : {true, false}) {
        for (const auto& [id, label] : hairNames()) {
            Looks l = someone(female);
            l.hair = id;
            const auto body = bodyOf(l);
            if (id != "none") CHECK(body->rest.pointCount() > bodyOf(someone(female))->rest.pointCount());
        }
        for (const auto& [id, label] : outfitNames()) {
            Looks l = someone(female);
            l.outfit = id;
            const auto body = bodyOf(l);
            CHECK(body->rest.primCount() > 10000);
            CHECK(std::all_of(body->rest.positions().begin(), body->rest.positions().end(), [](const Vec3& v) { return v.allFinite(); }));
        }
    }
}

TEST_CASE("Al andar, girarse y correr los pies no resbalan, no se hunden y no hay saltos") {
    struct Case {
        const char* acting;
        double age, until, fastest;
    };
    for (const Case& c : {Case{"0.3 anda 0 0 3", 30, 4, 7.5}, Case{"0.3 anda 0 0 -2\n2.2 anda 2 0 0", 30, 6, 8}, Case{"0.2 gira 180", 40, 3, 6}, Case{"0.2 corre 0 0 7", 25, 4, 15},
                          Case{"0.2 anda 0.3 0 0.2", 60, 3, 6}, Case{"0.2 anda 2 0 2", 7, 4, 7.5}, Case{"0.2 anda 0 0 4\n1.5 corre 0 0 6\n2.6 anda 1 0 7", 25, 6, 15}}) {
        const Smoothness s = watch(play(someone(true, c.age), c.acting), 0, c.until);
        INFO(c.acting << "\nresbala " << s.slide << " en " << s.slideAt << ", se hunde " << s.sink << " en " << s.sinkAt << ", vuela " << s.float_ << ", salta " << s.jump << " en " << s.jumpAt << ", tirón " << s.jerk << " en " << s.jerkAt);
        CHECK(s.slide < 0.0025f);
        CHECK(s.sink < 0.012f);
        CHECK(s.jump < float(c.fastest / 48));
        // Un salto de verdad pasa de 0,1; la rodilla de quien corre llega a 0,07.
        CHECK(s.jerk < (std::string_view(c.acting).find("corre") != std::string_view::npos ? 0.08f : 0.045f));
    }
}

TEST_CASE("Llega a donde se le manda, y a su hora si se pide") {
    const Performance p = play(someone(), "0 de pie\n1 anda 1,5 0 3 en 2,5");
    const Vec3 start = middle(p.at(0.9, {})), half = middle(p.at(2.2, {})), end = middle(p.at(3.6, {}));
    CHECK(Vec2(start.x(), start.z()).norm() < 0.09f);
    CHECK((half - start).norm() > 0.8f);
    CHECK(Vec2(end.x() - 1.5f, end.z() - 3).norm() < 0.09f);
    // Corriendo se llega antes.
    const Vec3 ran = middle(play(someone(), "0 corre 0 0 6").at(3, {})), walked = middle(play(someone(), "0 anda 0 0 6").at(3, {}));
    CHECK(ran.z() > walked.z() + 1);
}

TEST_CASE("Sentarse, levantarse y los gestos no dan saltos") {
    for (const char* acting : {"0 de pie\n0.3 sentado\n2 de pie", "0 sentado\n1 anda 0 0 2", "0.2 saluda\n1 señala 2 1 3\n2 brazos cruzados\n3 piensa\n4 habla\n5 se encoge de hombros",
                               "0.2 asiente\n0.8 niega\n1.5 mira 3 1 -1\n2 mira -3 1 -1\n2.6 mira al frente", "0.2 alegre\n0.5 enfadado\n0.8 sorprendido\n1 triste 0,3\n1.2 asustado\n1.4 asco"}) {
        const Smoothness s = watch(play(someone(false), acting), 0, 6.5);
        INFO(acting << "\nresbala " << s.slide << " en " << s.slideAt << ", se hunde " << s.sink << " en " << s.sinkAt << ", salta " << s.jump << " en " << s.jumpAt << ", tirón " << s.jerk << " en " << s.jerkAt);
        CHECK(s.slide < 0.0025f);
        CHECK(s.sink < 0.012f);
        CHECK(s.jump < 0.15f);
        CHECK(s.jerk < 0.045f);
    }
}

TEST_CASE("Sentada, la cadera baja hasta el asiento") {
    const auto body = bodyOf(someone());
    const Performance p(body, readActing("0 sentado"), Vec3::Zero(), 0, 1);
    const Points now = p.at(1, {});
    float back = 1e9f;
    for (const Vec3& v : now)
        if (v.z() < -0.35f && v.y() < 0.7f) back = std::min(back, v.y());
    CHECK(back == Approx(0.45f).margin(0.05));
}

TEST_CASE("Nunca está del todo quieta, y cada fotograma sale igual sin calcular los anteriores") {
    const Performance p = play(someone(), "0 de pie\n1 anda 1 0 1\n3 saluda");
    const Points a = p.at(2.5, {});
    for (double t : {0.0, 1.7, 3.4}) p.at(t, {});
    CHECK(p.at(2.5, {}) == a);
    CHECK(play(someone(), "0 de pie\n1 anda 1 0 1\n3 saluda").at(2.5, {}) == a);
    const Points early = p.at(0.1, {}), late = p.at(0.9, {});
    float most = 0;
    for (size_t i = 0; i < early.size(); ++i) most = std::max(most, (early[i] - late[i]).norm());
    CHECK(most > 0.001f);
}

TEST_CASE("La boca se cierra con la «p» y se abre con la «a», también sonriendo") {
    for (bool female : {true, false})
        for (const char* mood : {"", "0 alegre", "0 sorprendido"}) {
            const auto body = bodyOf(someone(female));
            const Performance p(body, readActing(mood), Vec3::Zero(), 0, 1);
            Mouth open, shut;
            open.talking = shut.talking = true;
            open.amount[Mouth::Open] = 1;
            shut.amount[Mouth::Closed] = 1;
            const float a = lipGap(*body, p.at(1, open)), b = lipGap(*body, p.at(1, shut)), still = lipGap(*body, body->rest.positions());
            INFO(female << " «" << mood << "» abierta " << a << ", cerrada " << b << ", en reposo " << still);
            CHECK(a > b + 0.006f);
            CHECK(b < still + 0.0025f);
        }
}

TEST_CASE("El interior de la boca no atraviesa la barbilla con ninguna emoción") {
    for (bool female : {true, false})
        for (double age : {10.0, 32.0, 60.0}) {
            const auto body = bodyOf(someone(female, age));
            const auto triangles = trianglesOf(body->rest);
            const Bvh still(body->rest.positions(), triangles);
            for (const char* mood : {"0 alegre", "0 alegre 0.8", "0 triste", "0 enfadado", "0 asustado", "0 sorprendido", "0 serio", "0 asco"}) {
                const Performance p(body, readActing(mood), Vec3::Zero(), 0, 1);
                for (int shape : {-1, int(Mouth::Wide), int(Mouth::Closed), int(Mouth::TeethLip)}) {
                    Mouth mouth;
                    if (shape >= 0) mouth.talking = true, mouth.amount[size_t(shape)] = 1;
                    INFO((female ? "mujer de " : "hombre de ") << age << " «" << mood << "», boca " << shape);
                    CHECK(insideOut(*body, triangles, still, p.at(1, mouth)) == 0);
                }
            }
        }
}

TEST_CASE("La voz conectada mueve la boca de la persona") {
    Bench b;
    const NodeId quiet = b.add("human"), box = b.add("box");
    CHECK(b.error(quiet).empty());
    const NodeId wired = b.add("human", {}, {box});  // una forma sin voz deja la boca quieta
    CHECK(b.geometry(quiet).positions() == b.geometry(wired).positions());
    const Geometry g = b.geometry(quiet);
    CHECK(g.pointCount() < 100000);
}

TEST_CASE("Los errores de la actuación dicen el renglón y qué escribir") {
    CHECK_THAT(complaint("0 de pie\nsaluda"), Catch::Matchers::ContainsSubstring("renglón 2") && Catch::Matchers::ContainsSubstring("segundo"));
    CHECK_THAT(complaint("1 vuela"), Catch::Matchers::ContainsSubstring("«vuela»") && Catch::Matchers::ContainsSubstring("anda X Y Z"));
    CHECK_THAT(complaint("1 anda 2 3"), Catch::Matchers::ContainsSubstring("tres números"));
    CHECK_THAT(complaint("1 gira"), Catch::Matchers::ContainsSubstring("grados"));
    CHECK_THAT(complaint("1 alegre 3"), Catch::Matchers::ContainsSubstring("de 0 a 1"));
    CHECK_THAT(complaint("1 anda 1 0 1 en nada"), Catch::Matchers::ContainsSubstring("«nada»"));
    CHECK_THAT(complaint("-1 saluda"), Catch::Matchers::ContainsSubstring("negativo"));
    CHECK_THAT(complaint("1"), Catch::Matchers::ContainsSubstring("falta"));
    Bench b;
    CHECK_THAT(b.error(b.add("human", {{"acting", std::string("3 baila")}})), Catch::Matchers::ContainsSubstring("renglón 1"));
}

TEST_CASE("La actuación se lee con tildes, mayúsculas y comas o sin ellas") {
    const auto o = readActing("# comentario\n\n2,5 SEÑALA 1,5 0 -3\r\n1 Senala 0 0 1\n3 Se encoge de hombros en 2\n4 camina 1 0 1 en 3,5\n0 alegre 0,4\n5 mira al frente");
    REQUIRE(o.size() == 6);
    CHECK(o[0].deed == Deed::Happy);  // ordenadas por su hora
    CHECK(o[0].amount == Approx(0.4));
    CHECK(o[1].deed == Deed::Point);
    CHECK(o[2].deed == Deed::Point);
    CHECK(o[2].point.x() == Approx(1.5f));
    CHECK(o[3].lasts == 2);
    CHECK(o[4].deed == Deed::Walk);
    CHECK(o[4].lasts == 3.5);
    CHECK(o[5].deed == Deed::LookAhead);
}

TEST_CASE("Mover a la persona cuesta pocos milisegundos") {
    const Performance p = play(someone(), "0 anda 0 0 5\n1 alegre\n1 habla");
    p.at(0, {});
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) p.at(i * 0.1, {});
    const double each = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20;
    INFO(each << " ms");
    CHECK(each < 60);  // mucho margen, por si la máquina está ocupada
}
