#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/picture.h"
#include "ff/roto.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <functional>
#include <numeric>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

float total(const std::vector<float>& v) { return std::accumulate(v.begin(), v.end(), 0.f); }

/// Manchas de varios tamaños que no se repiten.
float texture(double x, double y) {
    return float(0.5 + 0.12 * std::sin(x * 0.31 + 1.3 * std::sin(y * 0.17)) + 0.12 * std::sin(y * 0.37 + 1.7 * std::sin(x * 0.11)) + 0.1 * std::sin((x + 2 * y) * 0.13) +
                 0.1 * std::sin((x * 1.3 - y) * 0.21));
}

/// Secuencia en la que `where(f, x, y)` dice qué lugar del fotograma 1 se ve en cada píxel.
NodeId video(Bench& b, const TempDir& dir, int frames, const std::function<Vec2d(int, double, double)>& where, int w = 160, int h = 120) {
    for (int f = 1; f <= frames; ++f) {
        Picture p(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const Vec2d q = where(f, x + 0.5, y + 0.5);
                const float v = texture(q.x(), q.y());
                p.at(x, y) = Vec4(v, v * 0.8f, v * 0.6f, 1);
            }
        savePicture(p, dir.path / ("v_" + std::to_string(1000 + f).replace(0, 1, "0") + ".exr"));
    }
    return b.add("image_load", {{"path", toUtf8(dir.path / "v_0001.exr")}, {"sequence", true}});
}

Picture frameOf(Bench& b, NodeId id, int frame) {
    const auto r = b.cooker.cook(b.graph, id, {}, {}, frame);
    if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
    return *r.geometry->picture;
}

/// Centro de lo que no es transparente, en píxeles.
Vec2d center(const Picture& p) {
    Vec2d sum = Vec2d::Zero();
    double weight = 0;
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            const double a = double(p.at(x, y).w());
            sum += Vec2d(x + 0.5, y + 0.5) * a;
            weight += a;
        }
    return sum / weight;
}

/// Punto blanco redondo en un lugar, en partes de la imagen.
NodeId sticker(Bench& b, Vec3 at) {
    return b.add("image_shape", {{"width", 160}, {"height", 120}, {"center", at}, {"size", Vec3(0.1f, 0.1f, 0)}});
}

}  // namespace

TEST_CASE("recorte: el texto se lee y se escribe igual", "[roto]") {
    const std::string text = "@1\n0 0\n0.5 0\n0 0.25\n@11\n0 0\n0.25 0\n0 0.5\n";
    Roto r = Roto::parse(text);
    CHECK(r.text() == text);
    REQUIRE(r.keys().size() == 2);
    CHECK(r.at(6)[1].isApprox(Vec2(0.375f, 0)));
    CHECK(r.at(-3) == r.at(1));
    CHECK(r.at(99) == r.at(11));
    CHECK(Roto::parse("# nota\n 0,0 \r\n1 0;\n\n0 1").text() == "0 0\n1 0\n0 1\n");
    for (const char* bad : {"", "0 0\n1 1", "0 0\n1 0\nx 1", "0 0 0\n1 0\n1 1", "@2\n0 0\n1 0\n0 1\n@3\n0 0\n1 0\n1 1\n0 1", "@1\n0 0\n1 0\n0 1\n@1\n0 0\n1 0\n0 1", "0 nan\n1 0\n0 1"})
        CHECK_THROWS_AS(Roto::parse(bad), CookError);
}

TEST_CASE("recorte: añadir, mover y quitar puntos vale para todos los fotogramas", "[roto]") {
    Roto r = Roto::parse("0 0\n1 0\n1 1\n0 1");
    CHECK(r.insert(1, false, Vec2(0.5f, -0.1f)) == 1);
    CHECK(r.keys()[0].points[1] == Vec2(0.5f, -0.1f));
    auto points = r.at(10);
    points[0] = Vec2(-1, -1);
    r.set(10, true, points);
    REQUIRE(r.keys().size() == 2);
    CHECK(r.at(1)[0] == Vec2(0, 0));
    CHECK(r.insert(10, true, Vec2(1.1f, 0.5f)) == 3);
    CHECK(r.keys()[0].points.size() == 6);
    CHECK(r.keys()[0].points[3].isApprox(Vec2(1, 0.5f)));
    // Sin animar, solo cambia el primero y no se pierde el resto.
    points = r.keys()[0].points;
    points[0] = Vec2(3, 3);
    r.set(10, false, points);
    CHECK(r.keys().size() == 2);
    CHECK(r.at(10)[0] == Vec2(-1, -1));
    CHECK(r.remove(0));
    CHECK(r.keys()[1].points.size() == 5);
    CHECK(r.remove(0));
    CHECK(r.remove(0));
    CHECK_FALSE(r.remove(0));  // quedan tres
}

TEST_CASE("recorte: el relleno cubre justo el contorno", "[roto]") {
    const std::vector<Vec2> square{{-0.25f, -0.25f}, {0.25f, -0.25f}, {0.25f, 0.25f}, {-0.25f, 0.25f}};
    CHECK(total(rotoFill(square, 40, 20)) == Approx(200));
    CHECK(total(rotoFill({square.rbegin(), square.rend()}, 40, 20)) == Approx(200));
    // Un cuarto de píxel de más por un lado se nota en el borde.
    std::vector<Vec2> wide = square;
    wide[1].x() = wide[2].x() = 0.25f + 0.25f / 40;
    CHECK(total(rotoFill(wide, 40, 20)) == Approx(202.5));
    // Un círculo por ocho puntos, suave, se acerca a su área.
    std::vector<Vec2> circle;
    for (int i = 0; i < 8; ++i) circle.emplace_back(0.4f * std::cos(float(i) * float(kPi) / 4), 0.4f * std::sin(float(i) * float(kPi) / 4));
    CHECK(total(rotoFill(rotoOutline(circle, true), 100, 100)) == Approx(kPi * 1600).epsilon(0.02));
    // Fuera de la imagen no pasa nada.
    for (Vec2& p : circle) p += Vec2(5, 5);
    CHECK(total(rotoFill(circle, 50, 50)) == 0);
}

TEST_CASE("recorte: el nodo corta la imagen o entrega una máscara animada", "[roto]") {
    Bench b;
    const NodeId color = b.add("image_color", {{"width", 80}, {"height", 40}});
    const NodeId id = b.add("image_roto", {{"feather", 0.0}, {"smooth", false}}, {color});
    CHECK_FALSE(b.graph.dependsOnTime(id));
    Picture p = frameOf(b, id, 1);
    CHECK(p.at(40, 20).w() == 1);
    CHECK(p.at(5, 5).isZero());
    b.graph.setParam(id, "invert", true);
    p = frameOf(b, id, 1);
    CHECK(p.at(40, 20).isZero());
    CHECK(p.at(5, 5).w() == 1);
    b.graph.setParam(id, "invert", false);
    b.graph.setParam(id, "mode", std::string("mask"));
    b.graph.setParam(id, "animate", true);
    b.graph.setParam(id, "shape", std::string("@1\n-0.5 -0.5\n-0.25 -0.5\n-0.25 0.5\n-0.5 0.5\n@11\n0.25 -0.5\n0.5 -0.5\n0.5 0.5\n0.25 0.5\n"));
    REQUIRE(b.graph.dependsOnTime(id));
    CHECK(frameOf(b, id, 1).at(5, 20) == Vec4(1, 1, 1, 1));
    CHECK(frameOf(b, id, 1).at(75, 20).isZero());
    CHECK(frameOf(b, id, 11).at(75, 20) == Vec4(1, 1, 1, 1));
    CHECK(frameOf(b, id, 6).at(40, 20).x() == 1);
    b.graph.setParam(id, "feather", 20.0);
    const float edge = frameOf(b, id, 1).at(20, 20).x();
    CHECK(edge > 0.3f);
    CHECK(edge < 0.7f);
    b.graph.setParam(id, "shape", std::string("hola"));
    CHECK_THAT(b.error(id), ContainsSubstring("línea 1"));
}

TEST_CASE("seguimiento: lo pegado va con el vídeo, con decimales de píxel", "[track]") {
    TempDir dir;
    Bench b;
    const auto path = [](int f) { return Vec2d(1.7 * (f - 1), 6 * std::sin(0.4 * (f - 1))); };
    const NodeId plate = video(b, dir, 16, [&](int f, double x, double y) { return Vec2d(Vec2d(x, y) - path(f)); });
    const Vec3 spot(-0.1f, 0.05f, 0);
    const NodeId id = b.add("image_track", {{"mode", std::string("attach")}, {"point", spot}, {"pattern", 16.0}, {"search", 12.0}}, {plate, sticker(b, spot)});
    const Vec2d start = center(frameOf(b, id, 1));
    CHECK((start - Vec2d(64, 54)).norm() < 0.05);
    for (const int f : {5, 16}) CHECK((center(frameOf(b, id, f)) - start - path(f)).norm() < 0.15);

    // Estabilizado, todos los fotogramas son como el primero.
    b.graph.setParam(id, "mode", std::string("steady"));
    const Picture first = frameOf(b, id, 1), last = frameOf(b, id, 16);
    float worst = 0;
    for (int y = 30; y < 90; ++y)
        for (int x = 40; x < 120; ++x) worst = std::max(worst, (first.at(x, y) - last.at(x, y)).cwiseAbs().maxCoeff());
    CHECK(worst < 0.03f);
}

TEST_CASE("seguimiento: con dos puntos se siguen el giro y el tamaño", "[track]") {
    TempDir dir;
    Bench b;
    const auto back = [](int f, double x, double y) {
        const double turn = -0.02 * (f - 1), scale = 1 / (1 + 0.01 * (f - 1));
        const Vec2d d = Vec2d(x, y) - Vec2d(80, 60);
        return Vec2d(Vec2d(80, 60) + scale * Vec2d(std::cos(turn) * d.x() - std::sin(turn) * d.y(), std::sin(turn) * d.x() + std::cos(turn) * d.y()));
    };
    const NodeId plate = video(b, dir, 12, back);
    // La pegatina no está en ninguno de los dos puntos: depende del giro.
    const NodeId id = b.add("image_track", {{"mode", std::string("attach")}, {"two", true}, {"point", Vec3(-0.25f, 0, 0)}, {"point2", Vec3(0.25f, 0, 0)}, {"pattern", 16.0}},
                            {plate, sticker(b, Vec3(0, 0.3f, 0))});
    const Vec2d now = center(frameOf(b, id, 12));
    CHECK((back(12, now.x(), now.y()) - Vec2d(80, 24)).norm() < 0.4);
}

TEST_CASE("seguimiento: explica por qué no puede", "[track]") {
    TempDir dir;
    Bench b;
    const NodeId flat = b.add("image_color", {{"width", 80}, {"height", 40}});
    CHECK_THAT(b.error(b.add("image_track", {}, {flat})), ContainsSubstring("lisa"));
    // A partir del fotograma 4 es otra toma.
    const NodeId plate = video(b, dir, 6, [](int f, double x, double y) { return f < 4 ? Vec2d(x, y) : Vec2d(y * 1.9 + 500, 900 - x * 1.7); });
    CHECK_THAT(b.error(b.add("image_track", {{"point", Vec3(0.7f, 0, 0)}}, {plate})), ContainsSubstring("fuera"));
    const NodeId id = b.add("image_track", {{"pattern", 25.0}, {"search", 4.0}}, {plate});
    CHECK(b.cooker.cook(b.graph, id, {}, {}, 3).reports.at(id).message.empty());
    CHECK_THAT(b.cooker.cook(b.graph, id, {}, {}, 6).reports.at(id).message, ContainsSubstring("fotograma 4"));
    b.graph.setParam(id, "mode", std::string("attach"));
    CHECK_THAT(b.error(id), ContainsSubstring("Conecta"));
}
