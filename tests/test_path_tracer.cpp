#include "cook_helpers.h"

#include "ff/look.h"
#include "ff/picture.h"
#include "ff/render/path_tracer.h"
#include "ff/render/render_nodes.h"
#include "ff/texture.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <tbb/global_control.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <thread>

using namespace ff;
using namespace fftest;
using Catch::Approx;

namespace {

/// Escena sin sol ni suelo, con un cielo blanco parejo por encima.
SceneSettings plainSky() {
    SceneSettings s;
    s.sun = 0;
    s.skyColor = Vec3(1, 1, 1);
    s.ground = false;
    s.hasCamera = true;
    return s;
}

Image render(Geometry g, const SceneSettings& s, int samples, int w = 32, int h = 32, bool denoise = false) {
    s.store(g);
    PathTracer tracer(std::make_shared<Geometry>(std::move(g)), {}, w, h);
    while (tracer.samples() < samples) tracer.addSample();
    return tracer.image(denoise);
}

/// Brillo medio de un cuadro de la imagen.
double level(const Image& im, int x0, int y0, int x1, int y1, int channel = 1) {
    double sum = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) sum += im.pixel(x, y)[channel];
    return sum / ((x1 - x0) * (y1 - y0));
}

Geometry shape(const char* type, std::vector<std::pair<std::string, ParamValue>> params, const Material& m) {
    Bench b;
    Geometry g = b.geometry(b.add(type, std::move(params)));
    setMaterial(g, m, "all");
    return g;
}

}  // namespace

TEST_CASE("materiales: se guardan por cara y viajan con las copias y las uniones", "[path]") {
    Bench b;
    const NodeId box = b.add("box");
    const NodeId red = b.add("material", {{"color", Vec3(1, 0, 0)}, {"metal", 1.0}}, {box});
    const NodeId both = b.add("merge", {}, {box, red});
    const Geometry g = b.geometry(both);
    const Materials look(g);
    CHECK(look.prim(0).color.x() < 0.7f);  // la que no tiene material conserva el normal
    CHECK(look.prim(0).roughness > 0.5f);
    CHECK(look.prim(6).color == Vec3(1, 0, 0));
    CHECK(look.prim(6).metal == 1);
    const NodeId points = b.add("scatter", {{"count", 3}}, {box});
    const Geometry copies = b.geometry(b.add("copy_to_points", {}, {red, points}));
    CHECK(Materials(copies).prim(17).color == Vec3(1, 0, 0));

    const NodeId broken = b.add("voronoi_fracture", {{"pieces", 5}}, {red});
    const NodeId cuts = b.add("material", {{"where", std::string("cuts")}, {"color", Vec3(0, 1, 0)}}, {broken});
    const Geometry pieces = b.geometry(cuts);
    const auto& inside = *pieces.prims.find<int32_t>(attr::inside);
    for (size_t i = 0; i < inside.size(); ++i) CHECK(Materials(pieces).prim(i).color == (inside[i] ? Vec3(0, 1, 0) : Vec3(1, 0, 0)));

    const NodeId dust = b.add("material", {{"color", Vec3(0, 0, 1)}}, {points});
    CHECK(Materials(b.geometry(dust)).point(2).color == Vec3(0, 0, 1));
}

TEST_CASE("escena: los valores llegan al render", "[path]") {
    Bench b;
    const NodeId scene = b.add("scene", {{"use_camera", true}, {"camera", Vec3(1, 2, 3)}, {"exposure", 1.5}, {"ground", false}}, {b.add("box")});
    const SceneSettings s = SceneSettings::of(b.geometry(scene));
    CHECK(s.hasCamera);
    CHECK(s.camera == Vec3(1, 2, 3));
    CHECK(s.exposure == 1.5f);
    CHECK_FALSE(s.ground);
    CHECK_FALSE(SceneSettings::of(Geometry()).hasCamera);
}

TEST_CASE("render final: una superficie blanca devuelve la luz que recibe", "[path]") {
    // Mirando desde arriba a un plano blanco bajo un cielo blanco se ve casi blanco:
    // ni gana ni pierde energía, sea mate, brillante o metálico.
    SceneSettings s = plainSky();
    s.camera = Vec3(0, 5, 0.01f);
    s.target = Vec3(0, 0, 0);
    const double sky = [&] {
        SceneSettings up = s;
        up.target = Vec3(0, 9, 0);
        return level(render(Geometry(), up, 4), 0, 0, 32, 32);
    }();
    for (const float metal : {0.f, 1.f})
        for (const float roughness : {0.05f, 0.3f, 1.f}) {
            const Geometry g = shape("grid", {{"size_x", 60.0}, {"size_z", 60.0}}, {Vec3(1, 1, 1), roughness, metal, 0, 0});
            CHECK(level(render(g, s, 64), 0, 0, 32, 32) == Approx(sky).epsilon(0.07));
        }
}

TEST_CASE("render final: el sol da sombra y el suelo la recoge", "[path]") {
    SceneSettings s;
    s.hasCamera = true;
    s.camera = Vec3(0, 12, 0.01f);
    s.target = Vec3(0, 0, 0);
    s.autoGround = false;
    s.sunHeight = 45;
    s.sunTurn = 90;  // desde +X: la sombra cae hacia -X
    const Image im = render(shape("box", {{"center", Vec3(0, 1, 0)}, {"size", Vec3(1, 2, 1)}}, {}), s, 32, 64, 64);
    CHECK(level(im, 16, 30, 20, 34) < 0.75 * level(im, 44, 30, 48, 34));
}

TEST_CASE("render final: las lámparas iluminan igual por los dos caminos", "[path]") {
    // Panel que da luz sobre un plano. La luz a una distancia d de un panel pequeño
    // de área A es E = L·A/d², y un blanco mate devuelve E/π.
    SceneSettings s = plainSky();
    s.sky = 0;
    s.camera = Vec3(0, 1, 0.01f);
    s.target = Vec3(0, 0, 0);
    s.fov = 5;
    Geometry g = shape("grid", {{"size_x", 4.0}, {"size_z", 4.0}}, {Vec3(1, 1, 1), 1, 0, 0, 0});
    g.append(shape("box", {{"center", Vec3(0, 3, 0)}, {"size", Vec3(0.4f, 0.01f, 0.4f)}}, {Vec3(1, 1, 1), 1, 0, 100, 0}));
    const double seen = level(render(g, s, 200), 0, 0, 32, 32);
    // Un panel que da exactamente esa luz, visto de frente, tiene el mismo brillo.
    const float expected = 100 * 0.16f / 9 / float(kPi) * 0.96f;
    SceneSettings front = s;
    const double same = level(render(shape("grid", {{"size_x", 4.0}, {"size_z", 4.0}}, {Vec3(1, 1, 1), 1, 0, expected, 0}), front, 4), 0, 0, 32, 32);
    CHECK(seen == Approx(same).epsilon(0.06));
}

TEST_CASE("render final: el vidrio deja ver lo de detrás y deja pasar el sol", "[path]") {
    SceneSettings s;
    s.hasCamera = true;
    s.camera = Vec3(0, 12, 0.01f);
    s.target = Vec3(0, 0, 0);
    s.autoGround = false;
    s.sunHeight = 60;
    s.sunTurn = 90;
    const std::vector<std::pair<std::string, ParamValue>> slab{{"center", Vec3(0, 1.5f, 0)}, {"size", Vec3(2, 0.2f, 2)}};
    const Image solid = render(shape("box", slab, {Vec3(0.1f, 0.1f, 0.1f)}), s, 32), clear = render(shape("box", slab, {Vec3(1, 1, 1), 0, 0, 0, 1}), s, 32);
    CHECK(level(clear, 14, 14, 18, 18) > 1.5 * level(solid, 14, 14, 18, 18));
}

TEST_CASE("render final: el humo tapa, el fuego alumbra", "[path]") {
    const auto cloud = [](float density, uint8_t heat) {
        Volume v;
        v.size = {16, 16, 16};
        v.voxel = 0.125f;
        v.origin = Vec3(-1, 0, -1);
        v.density.assign(4096, 65535);
        v.heat.assign(4096, heat);
        v.densityScale = density;
        v.color = Vec3(0.2f, 0.2f, 0.2f);
        Geometry g;
        g.volumes = {std::make_shared<Volume>(v)};
        return g;
    };
    SceneSettings s = plainSky();
    s.camera = Vec3(0, 1, 9);
    const Image empty = render(cloud(0, 0), s, 8), smoke = render(cloud(3, 0), s, 16);
    CHECK(level(smoke, 14, 14, 18, 18) < 0.8 * level(empty, 14, 14, 18, 18));
    CHECK(level(smoke, 0, 0, 3, 3) == Approx(level(empty, 0, 0, 3, 3)).margin(3));
    s.sky = 0;
    s.ground = true;
    s.autoGround = false;
    const Image fire = render(cloud(0, 255), s, 32), dark = render(cloud(0, 0), s, 4);
    CHECK(level(dark, 0, 0, 32, 32) == 0);
    CHECK(level(fire, 14, 14, 18, 18, 0) > 200);
    CHECK(level(fire, 2, 24, 6, 30, 0) > 20);  // el suelo de alrededor
}

TEST_CASE("render final: limpiar el grano lo acerca a la imagen buena", "[path]") {
    Bench b;
    Geometry g = b.geometry(b.add("sphere", {{"center", Vec3(0, 1, 0)}}));
    SceneSettings s;
    s.hasCamera = true;
    s.camera = Vec3(3, 3, 6);
    const Image good = render(g, s, 400, 48, 48), noisy = render(g, s, 4, 48, 48), clean = render(g, s, 4, 48, 48, true);
    const auto error = [&](const Image& im) {
        double sum = 0;
        for (size_t i = 0; i < im.rgba.size(); ++i) sum += std::pow(double(im.rgba[i]) - good.rgba[i], 2);
        return sum;
    };
    CHECK(error(clean) < 0.5 * error(noisy));
}

TEST_CASE("render final: tamaños y materiales imposibles no lo cierran", "[path]") {
    std::vector<Vec3> positions;
    for (int i = 0; i < 20; ++i) positions.push_back(Vec3(float(i), 0, 0));
    Geometry g = Geometry::fromPoints(positions);
    g.points.edit<float>(attr::size).assign(20, 0.5f);
    g.points.edit<float>(attr::size)[7] = std::numeric_limits<float>::infinity();
    g.points.edit<float>(attr::size)[8] = std::nanf("");
    setMaterial(g, {Vec3(1, 1, 1), std::nanf(""), std::nanf(""), std::numeric_limits<float>::infinity(), 0}, "all");
    CHECK(render(g, {}, 2).rgba.size() == 4096);
    CHECK(Materials(g).point(0).metal == 0);
}

TEST_CASE("render final: se repite con cualquier número de hilos y se puede parar", "[path]") {
    Bench b;
    const Geometry g = b.geometry(b.add("sphere"));
    const Image many = render(g, {}, 3);
    {
        const tbb::global_control one(tbb::global_control::max_allowed_parallelism, 1);
        CHECK(render(g, {}, 3).rgba == many.rgba);
    }
    PathTracer tracer(std::make_shared<Geometry>(g), {}, 8, 8);
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(tracer.addSample(stop.get_token()));
    CHECK(tracer.samples() == 0);
    CHECK_THROWS_AS(PathTracer(std::make_shared<Geometry>(g), {}, 0, 8), std::invalid_argument);
}

TEST_CASE("render final: la imagen de un material se ve en su sitio", "[path]") {
    TempDir dir;
    Image halves{64, 1, {}};
    for (int i = 0; i < 64; ++i)
        for (int v : {i < 32 ? 230 : 20, 20, i < 32 ? 20 : 230, 255}) halves.rgba.push_back(uint8_t(v));
    savePng(halves, dir.path / "a.png");
    Material m;
    m.color = Vec3(1, 1, 1);
    m.roughness = 1;
    m.texture = textures::add(dir.path / "a.png");
    Bench b;
    Geometry g = b.geometry(b.add("uv", {{"mode", std::string("plane")}, {"axis", std::string("y")}, {"fit", true}}, {b.add("grid")}));
    setMaterial(g, m, "all");
    SceneSettings s = plainSky();
    s.camera = Vec3(0, 2, 0.001f);
    s.target = Vec3(0, 0, 0);
    s.fov = 20;
    const Image im = render(g, s, 16);
    CHECK(level(im, 4, 4, 12, 28, 0) > 3 * level(im, 4, 4, 12, 28, 2));
    CHECK(level(im, 20, 4, 28, 28, 2) > 3 * level(im, 20, 4, 28, 28, 0));
}

TEST_CASE("render final: el relieve inclina la luz sin mover la superficie", "[path]") {
    TempDir dir;
    // Una rampa: sube hacia la derecha.
    Image ramp{64, 1, {}};
    for (int i = 0; i < 64; ++i)
        for (int k = 0; k < 4; ++k) ramp.rgba.push_back(k == 3 ? 255 : uint8_t(i * 4));
    savePng(ramp, dir.path / "r.png");
    const auto look = [&](float height, float turn) {
        Material m;
        m.roughness = 1;
        m.bumpTexture = textures::add(dir.path / "r.png");
        m.bump = height;
        Bench b;
        Geometry g = b.geometry(b.add("uv", {{"mode", std::string("plane")}, {"axis", std::string("y")}, {"fit", true}}, {b.add("grid")}));
        setMaterial(g, m, "all");
        SceneSettings s = plainSky();
        s.sky = 0;
        s.sun = 1;
        s.sunHeight = 45;
        s.sunTurn = turn;
        s.camera = Vec3(0, 2, 0.001f);
        s.target = Vec3(0, 0, 0);
        s.fov = 20;
        return level(render(g, s, 8), 10, 10, 22, 22);
    };
    const double flat = look(0, -90);
    CHECK(look(0.6f, -90) > flat * 1.06);  // la cuesta mira al sol, que está a la izquierda
    CHECK(look(0.6f, 90) < flat * 0.94);
}

TEST_CASE("render final: el mapa de normales inclina la luz", "[path]") {
    TempDir dir;
    // Mira hacia la derecha de la imagen, que en este plano es +X.
    savePng(Image{1, 1, {200, 128, 230, 255}}, dir.path / "n.png");
    const auto look = [&](float amount, float turn, bool flip = false) {
        Material m;
        m.roughness = 1;
        m.normalTexture = textures::add(dir.path / "n.png");
        m.normalAmount = amount;
        Bench b;
        Geometry g = b.geometry(b.add("uv", {{"mode", std::string("plane")}, {"axis", std::string("y")}, {"fit", true}, {"turn", flip ? 180. : 0.}}, {b.add("grid")}));
        setMaterial(g, m, "all");
        SceneSettings s = plainSky();
        s.sky = 0;
        s.sun = 1;
        s.sunHeight = 45;
        s.sunTurn = turn;
        s.camera = Vec3(0, 2, 0.001f);
        s.target = Vec3(0, 0, 0);
        s.fov = 20;
        return level(render(g, s, 8), 10, 10, 22, 22);
    };
    const double plain = look(0, 90);
    const double right = look(1, 90), left = look(1, -90);
    CHECK(right > plain * 1.06);
    CHECK(left < plain * 0.94);
    // Girar la imagen media vuelta gira también las normales.
    CHECK(look(1, 90, true) < plain * 0.94);
}

TEST_CASE("render final: la imagen de rugosidad cambia el brillo", "[path]") {
    TempDir dir;
    savePng(Image{1, 1, {0, 0, 0, 255}}, dir.path / "n.png");
    Material m;
    m.color = Vec3(1, 1, 1);
    m.metal = 1;
    m.roughness = 1;
    const auto look = [&] {
        Geometry g = shape("grid", {}, m);
        SceneSettings s = plainSky();
        s.skyColor = Vec3(0, 0, 1);
        s.camera = Vec3(0, 0.4f, 2);
        s.target = Vec3(0, 0, 0);
        s.fov = 10;
        return level(render(g, s, 64), 12, 12, 20, 20, 0);
    };
    const double rough = look();
    m.roughTexture = textures::add(dir.path / "n.png");
    CHECK(look() > rough * 1.05);  // pulido, refleja el horizonte claro y no el cielo azul
}

TEST_CASE("El nodo de render entrega una imagen con distancia, forma y fondo transparente") {
    registerRenderNodes();
    registerRenderNodes();  // repetirlo no hace nada
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(1, 1, 1)}});
    const NodeId scene = b.add("scene", {{"ground", false}, {"use_camera", true}, {"camera", Vec3(0, 0, 5)}, {"target", Vec3(0, 0, 0)}}, {box});
    const auto shot = [&](bool transparent, bool denoise) {
        const NodeId id = b.add("image_render", {{"width", 40}, {"height", 40}, {"samples", 8}, {"transparent", transparent}, {"denoise", denoise}}, {scene});
        return *b.geometry(id).picture;
    };
    for (const bool denoise : {false, true}) {
        const Picture p = shot(true, denoise);
        REQUIRE(p.width == 40);
        CHECK(p.at(20, 20).w() == Approx(1));
        CHECK(p.at(1, 1).isZero(1e-4f));
        CHECK(p.depth[20 * 40 + 20] == Approx(4.5).margin(0.05));
        CHECK(std::isinf(p.depth[0]));
        CHECK(p.normal[20 * 40 + 20].z() == Approx(1).margin(1e-3));
    }
    CHECK(shot(false, false).at(1, 1).w() == 1.f);

    // Lo mismo que se ve en la ventana de render.
    const Geometry g = b.geometry(scene);
    PathTracer tracer(std::make_shared<Geometry>(g), {}, 40, 40);
    while (tracer.samples() < 8) tracer.addSample();
    const Image direct = tracer.image(false), composed = shot(false, false).image();
    for (size_t i = 0; i < direct.rgba.size(); ++i) REQUIRE(std::abs(int(direct.rgba[i]) - int(composed.rgba[i])) <= 1);
}

TEST_CASE("Sin cámara, el nodo de render encuadra el objeto") {
    registerRenderNodes();
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(8, 8, 8)}, {"center", Vec3(100, 4, 0)}});
    const Picture p = *b.geometry(b.add("image_render", {{"width", 40}, {"height", 30}, {"samples", 1}}, {box})).picture;
    CHECK(std::isfinite(p.depth[15 * 40 + 20]));
}

TEST_CASE("El render de un nodo se puede interrumpir") {
    registerRenderNodes();
    Bench b;
    const NodeId id = b.add("image_render", {{"samples", 4000}}, {b.add("box")});
    std::stop_source stop;
    std::jthread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        stop.request_stop();
    });
    CHECK(b.cooker.cook(b.graph, id, {}, stop.get_token()).cancelled);
}

TEST_CASE("Los bordes sobre fondo transparente tienen el color del objeto") {
    registerRenderNodes();
    Bench b;
    // Luz pareja: todo lo que se vea de la caja tiene el mismo color, también en el borde.
    const NodeId box = b.add("transform", {{"rotate", Vec3(0, 0, 9)}}, {b.add("box", {{"size", Vec3(1, 1, 1)}})});
    const NodeId lamp = b.add("material", {{"color", Vec3(0.5f, 0.5f, 0.5f)}, {"emission", 1.0}}, {box});
    const NodeId scene = b.add("scene", {{"ground", false}, {"sun", 0.0}, {"sky", 0.0}, {"use_camera", true}, {"camera", Vec3(0, 0, 5)}, {"target", Vec3(0, 0, 0)}}, {lamp});
    for (const bool denoise : {false, true}) {
        const Picture p = *b.geometry(b.add("image_render", {{"width", 60}, {"height", 60}, {"samples", 8}, {"transparent", true}, {"denoise", denoise}}, {scene})).picture;
        const float inside = p.at(30, 30).x();
        int edges = 0;
        for (const Vec4& c : p.color)
            if (c.w() > 0.05f && c.w() < 0.95f) {
                ++edges;
                REQUIRE(c.x() / c.w() == Approx(inside).epsilon(0.02));
            }
        CHECK(edges > 20);
    }
}

TEST_CASE("La distancia de un píxel del borde es la de lo que más ocupa") {
    registerRenderNodes();
    Bench b;
    // Girada, sus bordes ocupan cada píxel en una parte distinta.
    const NodeId box = b.add("transform", {{"rotate", Vec3(0, 0, 9)}}, {b.add("box", {{"size", Vec3(1, 1, 1)}})});
    const NodeId scene = b.add("scene", {{"ground", false}, {"use_camera", true}, {"camera", Vec3(0, 0, 5)}, {"target", Vec3(0, 0, 0)}, {"fov", 30.0}}, {box});
    const auto shot = [&](int size) {
        return *b.geometry(b.add("image_render", {{"width", size}, {"height", size}, {"samples", 40}, {"transparent", true}}, {scene})).picture;
    };
    const Picture wide = shot(60);
    int faint = 0, strong = 0;
    for (size_t i = 0; i < wide.color.size(); ++i) {
        const float a = wide.color[i].w();
        if (a > 0 && a < 0.4f) {
            ++faint;
            REQUIRE(std::isinf(wide.depth[i]));
        } else if (a > 0.6f) {
            ++strong;
            REQUIRE(std::isfinite(wide.depth[i]));
        }
    }
    CHECK(faint > 0);
    CHECK(strong > 100);
    CHECK(shot(59).depth[59 * 29 + 29] == Approx(4.5).margin(0.02));
}

TEST_CASE("render final: la pintura tapa el material y se mezcla con luz lineal", "[path]") {
    // Un panel que solo da su propia luz enseña su color tal cual.
    SceneSettings s = plainSky();
    s.sky = 0;
    s.camera = Vec3(0, 2, 0.001f);
    s.target = Vec3(0, 0, 0);
    s.fov = 10;
    const Vec3 base(0.2f, 0.6f, 0.9f), over(0.9f, 0.3f, 0.1f);
    const auto panel = [&](const Vec3& color) { return shape("grid", {{"size_x", 2.0}, {"size_z", 2.0}}, {color, 1, 0, 1, 0}); };
    const auto look = [&](const Geometry& g) {
        const Image im = render(g, s, 4);
        return Vec3(float(level(im, 8, 8, 24, 24, 0)), float(level(im, 8, 8, 24, 24, 1)), float(level(im, 8, 8, 24, 24, 2)));
    };
    const auto paint = [&](float amount, const Vec3& color) {
        Geometry g = panel(base);
        g.points.edit<Vec3>(attr::paint).assign(g.pointCount(), Vec3(color * amount));
        g.points.edit<float>(attr::paintAmount).assign(g.pointCount(), amount);
        return g;
    };
    const auto same = [](const Vec3& a, const Vec3& b) { return (a - b).cwiseAbs().maxCoeff() < 1.5f; };
    CHECK(same(look(paint(1, over)), look(panel(over))));
    for (const float amount : {0.25f, 0.5f})
        CHECK(same(look(paint(amount, over)), look(panel(toDisplay(toLinear(base) * (1 - amount) + toLinear(over) * amount)))));
    const Vec3 plain = look(panel(base));
    CHECK(look(paint(0, over)) == plain);
    CHECK(look(paint(std::nanf(""), over)) == plain);
    Geometry half = paint(1, over);
    half.points.remove(attr::paint);
    CHECK(look(half) == plain);
    CHECK(look(paint(1, Vec3(std::numeric_limits<float>::infinity(), 0, 0))).x() < 30);
}

namespace {

/// Fotografía de 360° gris con un sol pequeño y muy fuerte, a 45° de altura y hacia -Z.
int32_t sunnyPhoto(const TempDir& dir, float sun, const Vec3& sky = Vec3(1, 1, 1)) {
    Picture p(128, 64);
    for (Vec4& c : p.color) c = Vec4(sky.x(), sky.y(), sky.z(), 1);
    if (sun > 0)
        for (int y = 15; y < 17; ++y)
            for (int x = 63; x < 65; ++x) p.at(x, y) = Vec4(sun, sun, sun, 1);
    const auto path = dir.path / ("cielo" + std::to_string(int(sun)) + ".hdr");
    savePicture(p, path);
    return textures::add(path);
}

}  // namespace

TEST_CASE("render final: una fotografía pareja ilumina como un cielo liso", "[path]") {
    const TempDir dir;
    SceneSettings s = plainSky();
    s.camera = Vec3(0, 5, 0.01f);
    s.target = Vec3(0, 0, 0);
    const Geometry g = shape("grid", {{"size_x", 60.0}, {"size_z", 60.0}}, {Vec3(0.8f, 0.8f, 0.8f), 1, 0, 0, 0});
    const Image plain = render(g, s, 32);
    s.environment = sunnyPhoto(dir, 0, Vec3(3, 3, 3));  // la luz se ajusta: da igual lo clara que sea la foto
    CHECK(level(render(g, s, 32), 0, 0, 32, 32) == Approx(level(plain, 0, 0, 32, 32)).epsilon(0.03));
    s.sky = 0.25f;
    CHECK(level(render(g, s, 32), 0, 0, 32, 32) < level(plain, 0, 0, 32, 32) * 0.7);
}

TEST_CASE("render final: el sol de una fotografía da sombra, gira y no deja puntos sueltos", "[path]") {
    const TempDir dir;
    SceneSettings s;
    s.hasCamera = true;
    s.camera = Vec3(0, 14, 0.01f);
    s.target = Vec3(0, 0, 0);
    s.sun = 0;
    s.autoGround = false;
    s.environment = sunnyPhoto(dir, 20000);
    const Geometry g = shape("box", {{"center", Vec3(0, 1, 0)}, {"size", Vec3(1, 2, 1)}}, {});
    const auto quarters = [&](const Image& im) {
        // Arriba en la imagen es -Z. La sombra va al lado contrario del sol.
        return std::array<double, 4>{level(im, 28, 12, 36, 20), level(im, 44, 28, 52, 36), level(im, 28, 44, 36, 52), level(im, 12, 28, 20, 36)};
    };
    const Image im = render(g, s, 32, 64, 64);
    const auto a = quarters(im);
    CHECK(a[2] < a[0] * 0.7);
    CHECK(a[2] < std::min(a[1], a[3]) * 0.7);
    // Al sol, el suelo es liso: ningún píxel se sale.
    for (int y = 4; y < 16; ++y)
        for (int x = 4; x < 16; ++x) CHECK(std::abs(im.pixel(x, y)[1] - level(im, 4, 4, 16, 16)) < 25);
    s.environmentTurn = 90;
    const auto b = quarters(render(g, s, 32, 64, 64));
    const auto dark = std::min_element(b.begin(), b.end()) - b.begin();
    CHECK((dark == 1 || dark == 3));
}

TEST_CASE("render final: la fotografía se ve de fondo y en los espejos", "[path]") {
    const TempDir dir;
    Picture p(64, 32);  // roja hacia -Z, azul hacia +Z
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) p.at(x, y) = x >= 16 && x < 48 ? Vec4(1, 0.05f, 0.05f, 1) : Vec4(0.05f, 0.05f, 1, 1);
    savePicture(p, dir.path / "dos.hdr");
    SceneSettings s = plainSky();
    s.environment = textures::add(dir.path / "dos.hdr");
    s.sky = 0.3f;
    s.camera = Vec3(0, 0, 5);
    s.target = Vec3(0, 0, 0);
    s.fov = 30;
    const Image im = render(shape("box", {{"size", Vec3(1, 1, 1)}}, {Vec3(1, 1, 1), 0.02f, 1, 0, 0}), s, 8);
    CHECK(im.pixel(1, 16)[0] > 2 * im.pixel(1, 16)[2]);   // el fondo, de frente
    CHECK(im.pixel(16, 16)[2] > 2 * im.pixel(16, 16)[0]);  // el espejo enseña lo de detrás de la cámara
}

TEST_CASE("render final: la piel deja pasar algo de luz roja a la sombra", "[path]") {
    SceneSettings s = plainSky();
    s.sky = 0;
    s.sun = 4;
    s.sunHeight = 0;
    s.sunTurn = 90;  // de lado
    s.camera = Vec3(0, 0, 1);
    s.target = Vec3(0, 0, 0);
    s.fov = 16;
    Material m;
    m.color = Vec3(0.8f, 0.6f, 0.5f);
    const std::vector<std::pair<std::string, ParamValue>> ball{{"radius", 0.1}};
    const Image dry = render(shape("sphere", ball, m), s, 48, 48, 48);
    m.skin = 1;
    const Image skin = render(shape("sphere", ball, m), s, 48, 48, 48);
    // Junto al borde de la sombra, del lado oscuro.
    double red = 0, blue = 0, before = 0;
    for (int y = 20; y < 28; ++y)
        for (int x = 0; x < 48; ++x)
            if (dry.pixel(x, y)[0] < 6) red += skin.pixel(x, y)[0], blue += skin.pixel(x, y)[2], before += dry.pixel(x, y)[0];
    CHECK(red > before + 25);
    CHECK(red > 1.5 * blue);
    // La luz se reparte, no se crea.
    CHECK(level(skin, 0, 0, 48, 48) < level(dry, 0, 0, 48, 48) * 1.15);
}

TEST_CASE("render final: el pelo brilla a lo ancho y no crea luz", "[path]") {
    SceneSettings s = plainSky();
    s.camera = Vec3(0, 5, 0.01f);
    s.target = Vec3(0, 0, 0);
    Material m{Vec3(1, 1, 1), 0.3f, 0, 0, 0};
    const std::vector<std::pair<std::string, ParamValue>> floor{{"size_x", 60.0}, {"size_z", 60.0}};
    const double plain = level(render(shape("grid", floor, m), s, 64), 0, 0, 32, 32);
    m.hair = 1;
    CHECK(level(render(shape("grid", floor, m), s, 64), 0, 0, 32, 32) < plain * 1.08);
}

TEST_CASE("render final: lo transparente de una imagen se recorta", "[path]") {
    const TempDir dir;
    Image leaf{64, 1, {}};
    for (int i = 0; i < 64; ++i)
        for (int v : {240, 20, 20, i < 32 ? 255 : 0}) leaf.rgba.push_back(uint8_t(v));
    savePng(leaf, dir.path / "hoja.png");
    Material m;
    m.color = Vec3(1, 1, 1);
    m.roughness = 1;
    m.texture = textures::add(dir.path / "hoja.png");
    Bench b;
    Geometry g = b.geometry(b.add("uv", {{"mode", std::string("plane")}, {"axis", std::string("y")}, {"fit", true}}, {b.add("grid")}));
    setMaterial(g, m, "all");
    SceneSettings s = plainSky();
    s.camera = Vec3(0, 2, 0.001f);
    s.target = Vec3(0, 0, 0);
    s.fov = 20;
    const Image im = render(g, s, 8);
    CHECK(level(im, 4, 4, 12, 28, 0) > 3 * level(im, 4, 4, 12, 28, 2));
    CHECK(level(im, 20, 4, 28, 28, 0) < 1.3 * level(im, 20, 4, 28, 28, 2));  // se ve el cielo de debajo
    // También deja pasar la luz: la sombra tiene la forma de la hoja.
    s.ground = true;
    s.autoGround = false;
    s.groundHeight = -0.5f;
    s.sky = 0.05f;
    s.sun = 4;
    s.sunHeight = 90;
    s.camera = Vec3(0, -0.2f, 0.3f);
    s.target = Vec3(0, -0.5f, 0);
    s.fov = 60;
    const Image under = render(g, s, 16);
    CHECK(level(under, 24, 12, 30, 20) > 3 * level(under, 2, 12, 8, 20));
}

TEST_CASE("render final: el fundido lleva a negro", "[path]") {
    SceneSettings s = plainSky();
    const Geometry g = shape("box", {}, {});
    s.fade = 0;
    CHECK(level(render(g, s, 2), 0, 0, 32, 32) == 0);
    s.fade = 0.5f;
    const double half = level(render(g, s, 2), 0, 0, 32, 32);
    s.fade = 1;
    CHECK(half < level(render(g, s, 2), 0, 0, 32, 32) * 0.85);
    CHECK(half > 10);
}
