#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/mesh_io.h"
#include "ff/picture.h"
#include "ff/sequence.h"

#include <chrono>
#include <thread>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <tbb/global_control.h>

using namespace ff;
using namespace fftest;
using Catch::Approx;

namespace {

/// Nodo de prueba que entrega una imagen hecha a mano.
Picture prepared;
void source() {
    static const bool once = [] {
        Registry::extend({.id = "test_picture", .label = "Prueba", .category = "Prueba", .description = "Para las pruebas.",
                          .inputs = {}, .params = {ParamSpec::integer("version", "Versión", 0, 0, 9)},
                          .cook = [](CookContext&) {
                              Geometry g;
                              g.picture = std::make_shared<Picture>(prepared);
                              return g;
                          }});
        return true;
    }();
    (void)once;
}

Picture flat(int w, int h, Vec4 color) {
    Picture p(w, h);
    std::fill(p.color.begin(), p.color.end(), color);
    return p;
}

struct ImageBench : Bench {
    int version = 0;
    ImageBench() { source(); }
    NodeId put(Picture p) {
        prepared = std::move(p);
        const NodeId id = add("test_picture", {{"version", ++version}});
        geometry(id);  // queda en la caché con este contenido
        return id;
    }
    Picture picture(NodeId id) {
        const Geometry g = geometry(id);
        REQUIRE(g.picture);
        return *g.picture;
    }
};

double sum(const Picture& p, int channel) {
    double s = 0;
    for (const Vec4& c : p.color) s += double(c[channel]);
    return s;
}

}  // namespace

TEST_CASE("Una imagen se guarda y se vuelve a leer igual") {
    TempDir dir;
    Picture p(3, 2);
    for (int i = 0; i < 6; ++i) p.color[size_t(i)] = Vec4(float(i) / 6, 0.5f, 1 - float(i) / 6, 1);
    p.color[4] = Vec4(0.25f, 0, 0, 0.5f);  // rojo medio transparente
    p.color[5] = Vec4::Zero();
    savePicture(p, dir.path / "a.png");
    const Picture q = loadPicture(dir.path / "a.png");
    REQUIRE(q.width == 3);
    REQUIRE(q.height == 2);
    for (size_t i = 0; i < 6; ++i) CHECK((q.color[i] - p.color[i]).cwiseAbs().maxCoeff() < 0.006f);

    // HDR conserva la luz por encima del blanco; JPG no guarda la transparencia.
    p.color[0] = Vec4(8, 4, 1, 1);
    savePicture(p, dir.path / "a.hdr");
    CHECK(loadPicture(dir.path / "a.hdr").color[0].x() == Approx(8).epsilon(0.02));
    savePicture(flat(16, 16, Vec4(0.2f, 0.2f, 0.2f, 1)), dir.path / "a.jpg");
    CHECK(loadPicture(dir.path / "a.jpg").color[40].y() == Approx(0.2).margin(0.01));
    CHECK_THROWS(savePicture(p, dir.path / "a.gif"));
    CHECK_THROWS(Picture(0, 5));
    CHECK_THROWS(Picture(100000, 100000));
}

TEST_CASE("EXR conserva la luz, la transparencia, la distancia y las normales") {
    TempDir dir;
    for (const int side : {5, 40}) {
        Picture p(side, side + 3);
        p.depth.assign(p.color.size(), std::numeric_limits<float>::infinity());
        p.normal.assign(p.color.size(), Vec3::Zero());
        for (size_t i = 0; i < p.color.size(); ++i) p.color[i] = Vec4(float(i) / 8, 0.25f, 0, 0.5f);
        p.color[7] = Vec4(300, 0.125f, 2, 1);
        p.depth[7] = 12.345f;
        p.normal[7] = Vec3(0, -1, 0.5f);
        savePicture(p, dir.path / "a.exr");
        const Picture q = loadPicture(dir.path / "a.exr");
        REQUIRE(q.width == p.width);
        REQUIRE(q.height == p.height);
        for (size_t i = 0; i < p.color.size(); ++i) CHECK((q.color[i] - p.color[i]).norm() <= 1e-3f * p.color[i].norm());
        REQUIRE(q.depth.size() == p.depth.size());
        CHECK(q.depth[7] == 12.345f);
        CHECK(std::isinf(q.depth[8]));
        REQUIRE(q.normal.size() == p.normal.size());
        CHECK(q.normal[7] == p.normal[7]);
    }
    CHECK(loadImage(dir.path / "a.exr").rgba[7 * 4 + 3] == 255);  // sirve también de textura
    // Sin capas de más si la imagen no las tiene.
    savePicture(flat(20, 20, Vec4(1, 1, 1, 1)), dir.path / "b.exr");
    CHECK(loadPicture(dir.path / "b.exr").depth.empty());

    // Un archivo dañado da un error, no un fallo.
    const std::string good = readFile(dir.path / "a.exr");
    uint32_t random = 7;
    for (int i = 0; i < 400; ++i) {
        std::string bad = i % 4 ? good : good.substr(0, good.size() * size_t(i) / 400);
        for (int k = 0; k < 3 && i % 4 && !bad.empty(); ++k) {
            random = random * 1664525 + 1013904223;
            bad[(random >> 8) % (k ? bad.size() : std::min<size_t>(bad.size(), 400))] = char(random >> 3);
        }
        dir.write("mal.exr", bad);
        try {
            loadPicture(dir.path / "mal.exr");
        } catch (const std::runtime_error&) {
        }
    }
}

TEST_CASE("Exportar guarda una malla o una imagen, según lo que haya") {
    TempDir dir;
    Geometry g;
    g.picture = std::make_shared<Picture>(flat(4, 4, Vec4(1, 1, 1, 1)));
    saveResult(g, dir.path / "a.png");
    CHECK(loadPicture(dir.path / "a.png").width == 4);
    CHECK_THROWS(saveResult(g, dir.path / "a.obj"));
    ImageBench b;
    saveResult(b.geometry(b.add("box")), dir.path / "b.obj");
    CHECK(std::filesystem::exists(dir.path / "b.obj"));
}

TEST_CASE("Leer imagen sigue una secuencia con el fotograma") {
    TempDir dir;
    for (int f = 1; f <= 3; ++f) savePicture(flat(2, 2, Vec4(float(f) / 4, 0, 0, 1)), dir.path / ("toma_000" + std::to_string(f) + ".png"));
    ImageBench b;
    const NodeId one = b.add("image_load", {{"path", toUtf8(dir.path / "toma_0001.png")}});
    const NodeId many = b.add("image_load", {{"path", toUtf8(dir.path / "toma_0001.png")}, {"sequence", true}});
    CHECK_FALSE(b.graph.dependsOnTime(one));
    REQUIRE(b.graph.dependsOnTime(many));
    CHECK(b.cooker.cook(b.graph, many, {}, {}, 3).geometry->picture->color[0].x() == Approx(0.75).margin(0.01));
    CHECK(b.cooker.cook(b.graph, one, {}, {}, 3).geometry->picture->color[0].x() == Approx(0.25).margin(0.01));
    CHECK(b.cooker.cook(b.graph, many, {}, {}, 9).reports.at(many).message.find("toma_0009") != std::string::npos);
    CHECK_FALSE(b.error(b.add("image_load")).empty());
}

TEST_CASE("Un nodo de imagen explica que falta una imagen") {
    ImageBench b;
    const NodeId box = b.add("box");
    CHECK(b.error(b.add("image_blur", {}, {box})).find("Renderizar escena") != std::string::npos);
}

TEST_CASE("Componer pone una imagen sobre otra") {
    ImageBench b;
    const NodeId front = b.put(flat(2, 2, Vec4(0.5f, 0, 0, 0.5f))), back = b.put(flat(2, 2, Vec4(0, 0, 1, 1)));
    const auto mode = [&](const char* m, double mix = 1) {
        return b.picture(b.add("image_merge", {{"mode", std::string(m)}, {"mix", mix}}, {front, back})).color[0];
    };
    CHECK(mode("over").isApprox(Vec4(0.5f, 0, 0.5f, 1)));
    CHECK(mode("over", 0.5).isApprox(Vec4(0.25f, 0, 0.75f, 1)));
    CHECK(mode("add").isApprox(Vec4(0.5f, 0, 1, 1)));
    CHECK(mode("multiply").isApprox(Vec4(0, 0, 0.5f, 1)));
    CHECK(mode("screen").isApprox(Vec4(0.5f, 0, 1, 1)));
    CHECK(mode("inside").isApprox(Vec4(0.5f, 0, 0, 0.5f)));
    CHECK(mode("outside").isApprox(Vec4(Vec4::Zero())));
    CHECK(mode("difference").isApprox(Vec4(0.5f, 0, 1, 1)));
}

TEST_CASE("Componer centra una imagen de otro tamaño y respeta la máscara") {
    ImageBench b;
    const NodeId small = b.put(flat(2, 2, Vec4(1, 1, 1, 1))), back = b.put(flat(6, 4, Vec4(0, 0, 0, 1)));
    const Picture p = b.picture(b.add("image_merge", {}, {small, back}));
    REQUIRE(p.width == 6);
    CHECK(sum(p, 0) == Approx(4));
    CHECK(p.at(2, 1).x() == 1.f);
    CHECK(p.at(3, 2).x() == 1.f);
    CHECK(p.at(1, 1).x() == 0.f);

    Picture half(6, 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 3; ++x) half.at(x, y) = Vec4(1, 1, 1, 1);
    const NodeId mask = b.put(half), white = b.put(flat(6, 4, Vec4(1, 1, 1, 1)));
    const Picture m = b.picture(b.add("image_merge", {}, {white, back, mask}));
    CHECK(m.at(0, 0).x() == 1.f);
    CHECK(m.at(5, 0).x() == 0.f);
}

TEST_CASE("Componer por distancia deja delante lo más cercano") {
    ImageBench b;
    Picture red = flat(2, 1, Vec4(1, 0, 0, 1)), blue = flat(2, 1, Vec4(0, 0, 1, 1));
    red.depth = {1, 5};
    blue.depth = {3, 3};
    const NodeId a = b.put(red), c = b.put(blue);
    const Picture p = b.picture(b.add("image_merge", {{"mode", std::string("depth")}}, {a, c}));
    CHECK(p.at(0, 0).x() == 1.f);
    CHECK(p.at(1, 0).z() == 1.f);
    REQUIRE(p.depth.size() == 2);
    CHECK(p.depth[0] == 1.f);
    CHECK(p.depth[1] == 3.f);
    const NodeId plain = b.put(flat(2, 1, Vec4(1, 1, 1, 1)));
    CHECK_FALSE(b.error(b.add("image_merge", {{"mode", std::string("depth")}}, {plain, c})).empty());
}

TEST_CASE("Corregir color sin cambios no toca la imagen") {
    ImageBench b;
    Picture p = flat(2, 2, Vec4(0.3f, 0.2f, 0.1f, 0.5f));
    p.color[1] = Vec4(3, 2, 1, 1);
    p.depth = {1, 2, 3, 4};
    const Picture q = b.picture(b.add("image_grade", {}, {b.put(p)}));
    for (size_t i = 0; i < 4; ++i) CHECK((q.color[i] - p.color[i]).cwiseAbs().maxCoeff() < 1e-3f);
    CHECK(q.depth == p.depth);
}

TEST_CASE("Corregir color cambia luz, color y contraste") {
    ImageBench b;
    const NodeId in = b.put(flat(1, 1, Vec4(0.2f, 0.1f, 0.05f, 0.5f)));
    const auto grade = [&](const char* name, ParamValue v) { return b.picture(b.add("image_grade", {{name, v}}, {in})).color[0]; };
    CHECK(grade("exposure", 1.0).isApprox(Vec4(0.4f, 0.2f, 0.1f, 0.5f), 1e-3f));
    const Vec4 gray = grade("saturation", 0.0);
    CHECK(gray.x() == Approx(gray.z()).margin(1e-5));
    CHECK(gray.w() == 0.5f);
    const Vec4 turned = grade("hue", 120.0);
    CHECK(turned.y() > turned.x());
    CHECK(turned.y() > turned.z());
    CHECK(grade("gamma", 2.0).x() > 0.2f);
    CHECK(grade("black", 0.2).z() > 0.05f);
    CHECK(grade("tint", Vec3(1, 0, 0)).y() == Approx(0).margin(1e-4));
    const NodeId dark = b.put(flat(1, 1, Vec4(0.02f, 0.02f, 0.02f, 1)));
    CHECK(b.picture(b.add("image_grade", {{"contrast", 1.5}}, {dark})).color[0].x() < 0.02f);
}

TEST_CASE("Desenfocar reparte la luz sin perderla") {
    ImageBench b;
    Picture dot(41, 41);
    dot.at(20, 20) = Vec4(1, 1, 1, 1);
    const NodeId in = b.put(dot);
    const Picture p = b.picture(b.add("image_blur", {{"size", 10.0}}, {in}));
    CHECK(sum(p, 0) == Approx(1).epsilon(0.01));
    CHECK(p.at(20, 20).x() < 0.1f);
    CHECK(p.at(18, 20).x() == Approx(p.at(22, 20).x()));
    CHECK(p.at(20, 18).x() == Approx(p.at(18, 20).x()));
    CHECK(p.at(18, 20).x() > p.at(16, 20).x());
    // Un color parejo sigue igual también en los bordes.
    const Picture same = b.picture(b.add("image_blur", {{"size", 30.0}}, {b.put(flat(20, 10, Vec4(0.4f, 0.4f, 0.4f, 1)))}));
    for (const Vec4& c : same.color) REQUIRE(c.x() == Approx(0.4f));
    CHECK(b.picture(b.add("image_blur", {{"size", 0.0}}, {in})).color == dot.color);
}

TEST_CASE("Enfocar y resplandor") {
    ImageBench b;
    Picture edge(20, 20);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x) edge.at(x, y) = x < 10 ? Vec4(0.3f, 0.3f, 0.3f, 1) : Vec4(0.6f, 0.6f, 0.6f, 1);
    const Picture sharp = b.picture(b.add("image_sharpen", {{"size", 5.0}, {"amount", 1.0}}, {b.put(edge)}));
    CHECK(sharp.at(9, 10).x() < 0.3f);
    CHECK(sharp.at(10, 10).x() > 0.6f);
    CHECK(sharp.at(1, 10).x() == Approx(0.3f).margin(1e-3));

    Picture lamp = flat(41, 41, Vec4(0.1f, 0.1f, 0.1f, 1));
    lamp.at(20, 20) = Vec4(5, 5, 5, 1);
    const Picture glow = b.picture(b.add("image_glow", {{"threshold", 0.8}, {"size", 10.0}, {"amount", 1.0}}, {b.put(lamp)}));
    CHECK(glow.at(22, 20).x() > 0.11f);
    CHECK(glow.at(0, 0).x() == Approx(0.1f).margin(1e-3));
}

TEST_CASE("El enfoque por distancia solo desenfoca lo que está lejos del foco") {
    ImageBench b;
    Picture p(60, 30);
    for (int y = 0; y < 30; ++y)
        for (int x = 0; x < 60; ++x) {
            p.at(x, y) = (x / 3 + y / 3) % 2 ? Vec4(1, 1, 1, 1) : Vec4(0, 0, 0, 1);
            p.depth.push_back(x < 30 ? 2.f : 20.f);
        }
    const NodeId in = b.put(p);
    const Picture q = b.picture(b.add("image_focus", {{"distance", 2.0}, {"range", 0.5}, {"size", 15.0}}, {in}));
    // Lo nítido no se ensucia con lo de detrás, ni siquiera junto al borde.
    for (int y = 0; y < 30; ++y)
        for (int x = 0; x < 30; ++x) REQUIRE((q.at(x, y) - p.at(x, y)).cwiseAbs().maxCoeff() < 1e-4f);
    CHECK(q.at(50, 15).x() == Approx(0.5).margin(0.2));
    CHECK_FALSE(b.error(b.add("image_focus", {}, {b.put(flat(4, 4, Vec4(1, 1, 1, 1)))})).empty());
}

TEST_CASE("La niebla crece con la distancia y cubre el fondo") {
    ImageBench b;
    Picture p = flat(3, 1, Vec4(0, 0, 0, 1));
    p.depth = {1, 6, std::numeric_limits<float>::infinity()};
    const Picture q = b.picture(b.add("image_fog", {{"start", 1.0}, {"end", 11.0}, {"color", Vec3(1, 1, 1)}, {"amount", 1.0}}, {b.put(p)}));
    CHECK(q.color[0].x() == Approx(0).margin(1e-5));
    CHECK(q.color[1].x() == Approx(0.5).margin(0.01));
    CHECK(q.color[2].x() == Approx(1));
    // Lo transparente sigue transparente, para poder poner otro cielo detrás.
    p.color[2] = Vec4::Zero();
    CHECK(b.picture(b.add("image_fog", {}, {b.put(p)})).color[2].isZero());
}

TEST_CASE("Quitar un fondo verde deja a la persona y limpia el reflejo") {
    ImageBench b;
    Picture p(3, 1);
    p.color = {Vec4(0.02f, 0.6f, 0.05f, 1), Vec4(0.6f, 0.35f, 0.25f, 1), Vec4(0.3f, 0.4f, 0.3f, 1)};
    const NodeId key = b.add("image_key", {{"color", Vec3(0.15f, 0.8f, 0.25f)}}, {b.put(p)});
    const Picture q = b.picture(key);
    CHECK(q.color[0].w() == Approx(0).margin(0.01));
    CHECK(q.color[0].y() == Approx(0).margin(0.01));
    CHECK(q.color[1].isApprox(p.color[1], 0.02f));
    CHECK(q.color[2].y() <= std::max(q.color[2].x(), q.color[2].z()) + 1e-4f);
    // Un azul funciona igual.
    Picture blue(2, 1);
    blue.color = {Vec4(0.02f, 0.05f, 0.6f, 1), Vec4(0.6f, 0.35f, 0.25f, 1)};
    const Picture r = b.picture(b.add("image_key", {{"color", Vec3(0.15f, 0.25f, 0.8f)}}, {b.put(blue)}));
    CHECK(r.color[0].w() == Approx(0).margin(0.01));
    CHECK(r.color[1].w() == Approx(1).margin(0.01));
}

TEST_CASE("Mover, girar y escalar una imagen") {
    ImageBench b;
    Picture p(20, 10);
    p.at(10, 5) = Vec4(1, 1, 1, 1);
    p.depth.assign(200, 3.f);
    const NodeId in = b.put(p);
    CHECK(b.picture(b.add("image_transform", {}, {in})).color == p.color);
    // Un cuarto del ancho a la derecha y una décima del alto hacia arriba.
    const Picture q = b.picture(b.add("image_transform", {{"move", Vec3(0.25f, 0.1f, 0)}}, {in}));
    CHECK(q.at(15, 4).x() == Approx(1).margin(1e-4));
    REQUIRE(q.depth.size() == 200);
    CHECK(q.depth[0] == std::numeric_limits<float>::infinity());

    const NodeId white = b.put(flat(20, 20, Vec4(1, 1, 1, 1)));
    CHECK(sum(b.picture(b.add("image_transform", {{"scale", 0.5}}, {white})), 3) == Approx(100).epsilon(0.02));
    CHECK(sum(b.picture(b.add("image_transform", {{"turn", 90.0}}, {white})), 3) == Approx(400).epsilon(0.01));
    Picture right(21, 21);
    right.at(18, 10) = Vec4(1, 1, 1, 1);
    // El giro positivo va hacia la izquierda, como en un plano.
    CHECK(b.picture(b.add("image_transform", {{"turn", 90.0}}, {b.put(right)})).at(10, 2).x() == Approx(1).margin(1e-3));
}

TEST_CASE("Cambiar el tamaño entero, llenando o estirando") {
    ImageBench b;
    const NodeId in = b.put(flat(20, 10, Vec4(1, 1, 1, 1)));
    const auto resize = [&](const char* fit) {
        return b.picture(b.add("image_size", {{"width", 10}, {"height", 10}, {"fit", std::string(fit)}}, {in}));
    };
    CHECK(resize("whole").width == 10);
    CHECK(sum(resize("whole"), 3) == Approx(50).epsilon(0.02));
    CHECK(sum(resize("fill"), 3) == Approx(100));
    CHECK(sum(resize("stretch"), 3) == Approx(100));
    // Al reducir se promedia: una cuadrícula fina queda gris.
    Picture grid(64, 64);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) grid.at(x, y) = (x + y) % 2 ? Vec4(1, 1, 1, 1) : Vec4(0, 0, 0, 1);
    const Picture small = b.picture(b.add("image_size", {{"width", 8}, {"height", 8}}, {b.put(grid)}));
    for (const Vec4& c : small.color) REQUIRE(c.x() == Approx(0.5).margin(0.01));
}

TEST_CASE("Máscaras con forma") {
    ImageBench b;
    const auto mask = [&](std::vector<std::pair<std::string, ParamValue>> params) {
        params.push_back({"width", 100});
        params.push_back({"height", 50});
        return b.picture(b.add("image_shape", params));
    };
    // El tamaño se da en partes de la altura: un círculo es redondo en cualquier formato.
    const Picture circle = mask({{"size", Vec3(0.5f, 0.5f, 0)}, {"softness", 0.0}});
    CHECK(sum(circle, 0) == Approx(kPi * 12.5 * 12.5).epsilon(0.03));
    CHECK(circle.at(50, 25).isApprox(Vec4(Vec4::Ones())));
    CHECK(circle.at(5, 5).isZero());
    const Picture rect = mask({{"shape", std::string("rectangle")}, {"size", Vec3(1, 0.5f, 0)}, {"softness", 0.0}});
    CHECK(sum(rect, 0) == Approx(50 * 25).epsilon(0.03));
    const Picture inverted = mask({{"size", Vec3(0.5f, 0.5f, 0)}, {"softness", 0.0}, {"invert", true}});
    CHECK(sum(circle, 0) + sum(inverted, 0) == Approx(5000));
    const Picture soft = mask({{"size", Vec3(0.5f, 0.5f, 0)}, {"softness", 0.5}});
    CHECK(soft.at(50, 25).x() > soft.at(60, 25).x());
    // Con una imagen conectada, toma su tamaño.
    CHECK(b.picture(b.add("image_shape", {}, {b.put(flat(7, 5, Vec4(1, 1, 1, 1)))})).width == 7);
}

TEST_CASE("Fondo de color y degradado") {
    ImageBench b;
    const Picture p = b.picture(b.add("image_color", {{"width", 4}, {"height", 9}, {"color", Vec3(1, 1, 1)}, {"gradient", true}, {"color_end", Vec3(0, 0, 0)}}));
    REQUIRE(p.height == 9);
    CHECK(p.at(0, 0).x() > 0.8f);
    CHECK(p.at(0, 8).x() < 0.1f);
    CHECK(p.at(0, 4).w() == 1.f);
}

TEST_CASE("Ver una capa enseña la distancia, la forma o la transparencia") {
    ImageBench b;
    Picture p = flat(2, 1, Vec4(0.2f, 0.2f, 0.2f, 0.25f));
    p.depth = {2, 10};
    p.normal = {Vec3(0, 0, 1), Vec3(1, 0, 0)};
    const NodeId in = b.put(p);
    const auto layer = [&](const char* name) { return b.picture(b.add("image_layer", {{"layer", std::string(name)}, {"start", 2.0}, {"end", 10.0}}, {in})); };
    CHECK(layer("alpha").color[0].isApprox(Vec4(0.25f, 0.25f, 0.25f, 1)));
    CHECK(layer("depth").color[0].x() == Approx(1));
    CHECK(layer("depth").color[1].x() == Approx(0).margin(1e-5));
    CHECK(layer("normal").color[1].x() == Approx(1));
    CHECK_FALSE(b.error(b.add("image_layer", {{"layer", std::string("normal")}}, {b.put(flat(2, 1, Vec4(1, 1, 1, 1)))})).empty());
}

TEST_CASE("Texto con tildes y varias líneas") {
    ImageBench b;
    const auto text = [&](std::string t, std::vector<std::pair<std::string, ParamValue>> more = {}) {
        more.push_back({"text", std::move(t)});
        more.push_back({"width", 200});
        more.push_back({"height", 100});
        more.push_back({"size", 20.0});
        return b.picture(b.add("image_text", more));
    };
    const Picture one = text("Hola");
    CHECK(sum(one, 3) > 100);
    // Centrado.
    double left = 0, right = 0;
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 200; ++x) (x < 100 ? left : right) += double(one.at(x, y).w());
    CHECK(left > 0.3 * right);
    CHECK(right > 0.3 * left);
    CHECK(sum(text("Hóla"), 3) > sum(one, 3) + 3);
    CHECK(sum(text("Hola\nHola"), 3) == Approx(2 * sum(one, 3)).epsilon(0.1));
    CHECK(sum(text(""), 3) == 0);
    CHECK(sum(text("\xff\xc3"), 3) >= 0);  // texto dañado: no falla
    CHECK(sum(text("Hola", {{"color", Vec3(1, 0, 0)}}), 1) == Approx(0));
    const NodeId back = b.put(flat(50, 30, Vec4(0, 0, 1, 1)));
    const Picture over = b.picture(b.add("image_text", {{"text", std::string("A")}, {"size", 50.0}}, {back}));
    CHECK(over.width == 50);
    CHECK(sum(over, 0) > 10);
    CHECK(over.at(0, 0).z() == 1.f);
}

TEST_CASE("Las imágenes ocupan sitio en la caché y no dependen de los hilos") {
    ImageBench b;
    Picture p(120, 90);
    for (size_t i = 0; i < p.color.size(); ++i) {
        p.color[i] = Vec4(float(i % 7) / 7, float(i % 11) / 11, float(i % 5) / 5, 1);
        p.depth.push_back(float(i % 13));
    }
    const NodeId in = b.put(p);
    CHECK(b.geometry(in).byteSize() >= 120 * 90 * 20);
    NodeId last = b.add("image_blur", {}, {in});
    last = b.add("image_focus", {}, {last});
    last = b.add("image_glow", {}, {last});
    last = b.add("image_transform", {{"turn", 13.0}, {"scale", 0.7}}, {last});
    const Picture many = b.picture(last);
    b.cooker.clearCache();
    prepared = p;
    const tbb::global_control one(tbb::global_control::max_allowed_parallelism, 1);
    CHECK(b.picture(last).color == many.color);
}

TEST_CASE("Guardar imagen se ofrece para exportar") {
    const NodeType* type = Registry::builtin().find("image_write");
    REQUIRE(type);
    CHECK(type->exportsFile);
    CHECK(type->findParam("path")->image);
}

TEST_CASE("imagen: mover una imagen grande se puede cancelar", "[images]") {
    Bench b;
    const NodeId big = b.add("image_color", {{"width", 4000}, {"height", 3000}});
    b.cook(big);
    const NodeId tiny = b.add("image_transform", {{"scale", 0.01}}, {big});
    std::stop_source stop;
    std::chrono::steady_clock::time_point asked;
    std::jthread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        asked = std::chrono::steady_clock::now();
        stop.request_stop();
    });
    b.cooker.cook(b.graph, tiny, {}, stop.get_token());
    later.join();
    CHECK(std::chrono::steady_clock::now() - asked < std::chrono::milliseconds(500));
}

TEST_CASE("imagen: reescribir un fotograma de una secuencia se nota", "[images]") {
    TempDir dir;
    for (const char* n : {"t_1.png", "t_2.png"}) savePng(Image{1, 1, {255, 0, 0, 255}}, dir.path / n);
    Bench b;
    const NodeId in = b.add("image_load", {{"path", toUtf8(dir.path / "t_1.png")}, {"sequence", true}});
    const auto red = [&] { return b.cooker.cook(b.graph, in, {}, {}, 2).geometry->picture->color[0].x(); };
    CHECK(red() == 1);
    const auto folder = std::filesystem::last_write_time(dir.path);
    savePng(Image{2, 1, {0, 0, 0, 255, 0, 0, 0, 255}}, dir.path / "t_2.png");
    std::filesystem::last_write_time(dir.path, folder);
    CHECK(red() == 0);
}
