#include "cook_helpers.h"

#include "ff/look.h"
#include "ff/picture.h"
#include "ff/render/path_tracer.h"
#include "ff/render/vulkan_api.h"
#include "ff/texture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <set>
#include <thread>

using namespace ff;
using namespace fftest;

namespace {

/// Con las capas de validación, cualquier aviso hace que el render pase al
/// procesador, y las pruebas lo notan porque onGpu() es falso.
const bool validating = [] {
#ifdef _WIN32
    return _putenv_s("FF_VULKAN_VALIDATION", "1") == 0;
#else
    return setenv("FF_VULKAN_VALIDATION", "1", 1) == 0;
#endif
}();

constexpr int kSize = 48, kZone = 8;

/// Las dos versiones usan los mismos números al azar, así que solo se separan
/// donde el redondeo cambia el camino de un rayo. Cada zona promedia 64 píxeles
/// de 16 muestras: que un 1 % de los caminos acabe en otro sitio mueve la media
/// menos de 0,01. Se deja el doble, y la mitad para la imagen entera.
constexpr float kZoneGap = 0.02f, kWholeGap = 0.005f;

std::string whyNot() {
    static const std::string problem = PathTracer(std::make_shared<Geometry>(), {}, 8, 8, false, RenderDevice::Gpu).gpuProblem();
    return problem;
}

#define NEEDS_GPU()                                           \
    if (!whyNot().empty()) {                                  \
        INFO(whyNot());                                       \
        REQUIRE(std::getenv("FF_REQUIRE_VULKAN") == nullptr); \
        SKIP("Este equipo no tiene Vulkan");                  \
    }

SceneSettings camera(Vec3 from, Vec3 to = Vec3::Zero()) {
    SceneSettings s;
    s.hasCamera = true;
    s.camera = from;
    s.target = to;
    return s;
}

Picture render(Geometry g, const SceneSettings& s, RenderDevice device, int samples = 16, bool transparent = false) {
    s.store(g);
    PathTracer tracer(std::make_shared<Geometry>(std::move(g)), {}, kSize, kSize, transparent, device);
    while (tracer.samples() < samples) tracer.addSample();
    INFO(tracer.gpuProblem());
    REQUIRE(tracer.onGpu() == (device == RenderDevice::Gpu));
    return tracer.picture(false);
}

struct Gap {
    float zone = 0, whole = 0, normal = 0, depth = 0;
};

/// Mayor diferencia entre las medias de las zonas de dos imágenes.
Gap gapOf(const Picture& a, const Picture& b) {
    Gap out;
    Vec4 whole = Vec4::Zero();
    for (int y = 0; y < kSize; y += kZone)
        for (int x = 0; x < kSize; x += kZone) {
            Vec4 sum = Vec4::Zero();
            Vec3 normal = Vec3::Zero();
            int differs = 0;
            for (int i = 0; i < kZone * kZone; ++i) {
                const auto n = size_t((y + i / kZone) * kSize + x + i % kZone);
                sum += a.color[n] - b.color[n];
                normal += a.normal[n] - b.normal[n];
                const float da = a.depth[n], db = b.depth[n];
                differs += std::isfinite(da) != std::isfinite(db) || (std::isfinite(da) && std::abs(da - db) > 0.01f * da);
            }
            whole += sum / float(kSize * kSize);
            out.zone = std::max(out.zone, (sum / float(kZone * kZone)).cwiseAbs().maxCoeff());
            out.normal = std::max(out.normal, (normal / float(kZone * kZone)).cwiseAbs().maxCoeff());
            out.depth = std::max(out.depth, float(differs) / float(kZone * kZone));
        }
    out.whole = whole.cwiseAbs().maxCoeff();
    return out;
}

void checkSame(const Picture& gpu, const Picture& cpu) {
    const Gap gap = gapOf(gpu, cpu);
    CHECK(gap.zone < kZoneGap);
    CHECK(gap.whole < kWholeGap);
    CHECK(gap.normal < kZoneGap);
    // Un píxel de cada zona puede caer en otro lado del borde.
    CHECK(gap.depth <= 1.f / (kZone * kZone));
}

struct Scene {
    Geometry geometry;
    SceneSettings settings;
    bool transparent = false;
};

/// La tarjeta da la imagen del procesador, y esa imagen no es la de `without`: así
/// se sabe que la prueba se enteraría si faltara lo que distingue a las dos escenas.
void checkFeature(const Scene& with, const Scene& without) {
    const Picture cpu = render(with.geometry, with.settings, RenderDevice::Cpu, 16, with.transparent);
    checkSame(render(with.geometry, with.settings, RenderDevice::Gpu, 16, with.transparent), cpu);
    CHECK(gapOf(render(without.geometry, without.settings, RenderDevice::Cpu, 16, without.transparent), cpu).zone > 2 * kZoneGap);
}

Geometry shape(const char* type, std::vector<std::pair<std::string, ParamValue>> params, const Material& m) {
    Bench b;
    Geometry g = b.geometry(b.add(type, std::move(params)));
    setMaterial(g, m, "all");
    return g;
}

Geometry balls(int count, float radius, const Material& m) {
    std::vector<Vec3> places;
    for (int i = 0; i < count; ++i) places.push_back(Vec3(float(i % 5) - 2, float(i / 25) * 0.7f + radius, float(i / 5 % 5) - 2));
    Geometry g = Geometry::fromPoints(places);
    g.points.edit<float>(attr::size).assign(places.size(), 2 * radius);
    setMaterial(g, m, "all");
    return g;
}

/// Manchas de colores distintos en cada píxel, siempre las mismas.
int32_t picture(const TempDir& dir, const char* name, int w, int h, bool normals = false) {
    Image image{w, h, {}};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int a = (x * 7 + y * 13) % 5 * 50 + 20, b = (x * 3 + y * 5) % 7 * 35 + 20, c = (x + y) % 2 * 160 + 40;
            if (normals)
                for (int v : {90 + a / 3, 90 + b / 3, 220, 255}) image.rgba.push_back(uint8_t(v));
            else
                for (int v : {a, b, c, 255}) image.rgba.push_back(uint8_t(v));
        }
    savePng(image, dir.path / name);
    return textures::add(dir.path / name);
}

Geometry cloud(float density, uint8_t heat, Vec3 origin, std::array<int, 3> size = {20, 24, 17}) {
    Volume v;
    v.size = size;
    v.voxel = 0.1f;
    v.origin = origin;
    const size_t count = size_t(size[0]) * size_t(size[1]) * size_t(size[2]);
    v.density.assign(count, 0);
    v.heat.assign(count, 0);
    for (int k = 0; k < size[2]; ++k)
        for (int j = 0; j < size[1]; ++j)
            for (int i = 0; i < size[0]; ++i) {
                if ((i / 5 + j / 7 + k / 6) % 3 == 0) continue;  // con huecos vacíos
                v.density[v.index(i, j, k)] = uint16_t(65535 - 2000 * j);
                v.heat[v.index(i, j, k)] = uint8_t(std::max(int(heat) - 8 * j, 0));
            }
    v.densityScale = density;
    v.color = Vec3(0.8f, 0.6f, 0.4f);
    Geometry g;
    g.volumes = {std::make_shared<Volume>(v)};
    return g;
}

}  // namespace

TEST_CASE("render en la tarjeta: malla con normales suaves, suelo, sol y cielo", "[gpu]") {
    NEEDS_GPU();
    Scene a{torus(48, 24), camera(Vec3(2, 2.5f, 3))}, b = a;
    b.settings.sun = 0;
    checkFeature(a, b);
    b = a;
    b.settings.sky = 0;
    checkFeature(a, b);
    b = a;
    b.settings.ground = false;
    checkFeature(a, b);
}

TEST_CASE("render en la tarjeta: cámara inclinada y lente con desenfoque", "[gpu]") {
    NEEDS_GPU();
    Scene a{balls(25, 0.4f, {Vec3(0.9f, 0.2f, 0.1f)}), camera(Vec3(1, 2, 4))}, b = a;
    a.settings.roll = 25;
    checkFeature(a, b);
    a = b;
    a.settings.aperture = 0.3f;
    checkFeature(a, b);
}

TEST_CASE("render en la tarjeta: bolas sueltas, también unas encima de otras", "[gpu]") {
    NEEDS_GPU();
    Geometry g = balls(125, 0.3f, {Vec3(0.2f, 0.7f, 0.3f), 0.2f, 0.5f});
    // Cien en el mismo sitio: su árbol no se puede dividir.
    Geometry pile = Geometry::fromPoints(std::vector<Vec3>(100, Vec3(0, 3, 0)));
    pile.points.edit<float>(attr::size).assign(100, 1.f);
    g.append(pile);
    checkFeature({g, camera(Vec3(4, 4, 6), Vec3(0, 1.5f, 0))}, {Geometry(), camera(Vec3(4, 4, 6), Vec3(0, 1.5f, 0))});
}

TEST_CASE("render en la tarjeta: lámparas con muestreo múltiple", "[gpu]") {
    NEEDS_GPU();
    // Un panel grande cerca de un espejo rugoso: cuentan los dos caminos.
    Scene a{shape("box", {{"center", Vec3(0, 2, 0)}, {"size", Vec3(1.5f, 0.05f, 1.5f)}}, {Vec3(1, 0.8f, 0.5f), 1, 0, 6, 0}), camera(Vec3(0, 2, 5), Vec3(0, 1, 0))};
    a.geometry.append(shape("sphere", {{"center", Vec3(0.6f, 0.5f, 0)}, {"radius", 0.5}}, {Vec3(0.9f, 0.9f, 0.9f), 0.3f, 1}));
    a.geometry.append(shape("sphere", {{"center", Vec3(-0.8f, 0.5f, 0)}, {"radius", 0.3}}, {Vec3(0.2f, 0.4f, 1), 1, 0, 2, 0}));
    a.settings.sun = 0;
    a.settings.sky = 0.05f;
    Scene b = a;
    setMaterial(b.geometry, {}, "all");
    checkFeature(a, b);
}

TEST_CASE("render en la tarjeta: vidrio y metal", "[gpu]") {
    NEEDS_GPU();
    const auto scene = [](const Material& left, const Material& right) {
        Geometry g = shape("sphere", {{"center", Vec3(-0.7f, 0.6f, 0)}, {"radius", 0.6}}, left);
        g.append(shape("box", {{"center", Vec3(0.8f, 0.5f, 0)}, {"size", Vec3(0.9f, 1, 0.9f)}}, right));
        return Scene{g, camera(Vec3(1, 1.6f, 4), Vec3(0, 0.5f, 0))};
    };
    checkFeature(scene({Vec3(0.7f, 1, 0.8f), 0, 0, 0, 1}, {Vec3(1, 0.5f, 0.3f), 0.5f, 0, 0, 0.6f}), scene({}, {}));
    checkFeature(scene({Vec3(1, 0.8f, 0.3f), 0.05f, 1}, {Vec3(0.9f, 0.9f, 1), 0.6f, 1}), scene({}, {}));
}

TEST_CASE("render en la tarjeta: imágenes de color, rugosidad, relieve y normales con cada proyección", "[gpu]") {
    NEEDS_GPU();
    TempDir dir;
    Material plain;
    plain.color = Vec3(0.9f, 0.9f, 0.9f);
    Material color = plain, rough = plain, bump = plain, normal = plain;
    color.texture = picture(dir, "c.png", 16, 9);
    rough.metal = 1;
    rough.roughTexture = picture(dir, "r.png", 5, 7);
    bump.bumpTexture = picture(dir, "b.png", 8, 8);
    bump.bump = 0.1f;
    normal.normalTexture = picture(dir, "n.png", 6, 6, true);
    normal.normalAmount = 2;
    SceneSettings s = camera(Vec3(1.5f, 1.8f, 2.6f), Vec3(0, 0, 0));
    s.ground = false;
    for (const char* mode : {"", "box", "plane", "cylinder", "sphere"}) {
        Bench b;
        NodeId id = b.add("sphere");
        if (*mode) id = b.add("uv", {{"mode", std::string(mode)}, {"fit", false}, {"turn", 20.0}}, {id});
        const Geometry g = b.geometry(id);
        const auto with = [&](const Material& m) {
            Geometry out = g;
            setMaterial(out, m, "all");
            return Scene{out, s};
        };
        INFO("proyección: " << mode);
        const Picture flat = render(with(plain).geometry, s, RenderDevice::Cpu);
        for (const Material& m : {color, rough, bump, normal}) {
            INFO("imágenes " << m.texture << " " << m.roughTexture << " " << m.bumpTexture << " " << m.normalTexture);
            const Picture cpu = render(with(m).geometry, s, RenderDevice::Cpu);
            checkSame(render(with(m).geometry, s, RenderDevice::Gpu), cpu);
            // El relieve se compensa en la media de una zona: basta con que cambien los píxeles.
            float change = 0;
            for (size_t i = 0; i < cpu.color.size(); ++i) change = std::max(change, (cpu.color[i] - flat.color[i]).cwiseAbs().maxCoeff());
            CHECK(change > 0.1f);
        }
    }
}

TEST_CASE("render en la tarjeta: humo y fuego", "[gpu]") {
    NEEDS_GPU();
    const Vec3 left(-2, 0, -1), right(0.2f, 0, -0.8f);
    Scene a{cloud(1.5f, 0, left), camera(Vec3(0, 2, 6), Vec3(0, 1, 0))}, b = a;
    a.geometry.append(cloud(0.5f, 255, right));
    a.geometry.append(shape("box", {{"center", Vec3(1.2f, 0.5f, 1.4f)}}, {}));
    a.geometry.volumes.push_back(cloud(1, 0, Vec3(-0.2f, 2.5f, 0), {9, 1, 9}).volumes[0]);  // de una sola capa
    REQUIRE(a.geometry.volumes.size() == 3);
    b.geometry = Geometry();
    checkFeature(a, b);
    a.transparent = true;
    a.settings.ground = false;
    checkFeature(a, {Geometry(), a.settings, true});
}

TEST_CASE("render en la tarjeta: fondo transparente", "[gpu]") {
    NEEDS_GPU();
    Scene a{unitCube(), camera(Vec3(1, 1, 3)), true}, b = a;
    a.settings.ground = b.settings.ground = false;
    b.transparent = false;
    checkFeature(a, b);
    CHECK(render(a.geometry, a.settings, RenderDevice::Gpu, 2, true).at(0, 0).isZero());
}

TEST_CASE("render en la tarjeta: pintura a mano, sola y sobre una imagen", "[gpu]") {
    NEEDS_GPU();
    TempDir dir;
    Material m;
    Scene b{torus(48, 24), camera(Vec3(2, 2.5f, 3))};
    for (const bool textured : {false, true}) {
        if (textured) m.texture = picture(dir, "p.png", 16, 16);
        setMaterial(b.geometry, m, "all");
        Scene a = b;
        const auto& places = a.geometry.positions();
        std::vector<float> amounts;
        std::vector<Vec3> colors;
        for (const Vec3& p : places) {
            amounts.push_back(std::clamp(0.5f + p.x(), 0.f, 1.f));
            colors.push_back(Vec3(0.1f, 0.9f, 0.2f) * amounts.back());
        }
        a.geometry.points.edit<float>(attr::paintAmount) = amounts;
        a.geometry.points.edit<Vec3>(attr::paint) = colors;
        checkFeature(a, b);
    }
}

TEST_CASE("render en la tarjeta: se repite y se puede parar a medias", "[gpu]") {
    NEEDS_GPU();
    Geometry g = torus();
    camera(Vec3(2, 2, 3)).store(g);
    const auto shared = std::make_shared<Geometry>(g);
    const auto tracer = [&] { return PathTracer(shared, {}, 400, 300, false, RenderDevice::Gpu); };
    PathTracer whole = tracer(), broken = tracer();
    CHECK_FALSE(whole.deviceName().empty());
    std::stop_source before;
    before.request_stop();
    CHECK_FALSE(broken.addSample(before.get_token()));
    CHECK(broken.samples() == 0);
    int stopped = 0;
    for (int i = 0; i < 3; ++i) {
        std::stop_source stop;
        std::jthread later([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            stop.request_stop();
        });
        while (broken.addSample(stop.get_token())) {}
        ++stopped;
    }
    CHECK(stopped == 3);
    // Lo que se dejó a medias no cuenta, y los envíos no han sido los mismos.
    while (broken.samples() < 12) REQUIRE(broken.addSample());
    while (whole.samples() < broken.samples()) REQUIRE(whole.addSample());
    CHECK(whole.onGpu());
    CHECK(whole.picture(false).color == broken.picture(false).color);
    CHECK(whole.picture(true).color == broken.picture(true).color);
}

TEST_CASE("render en la tarjeta: varios a la vez no se estorban", "[gpu]") {
    NEEDS_GPU();
    const Scene a{torus(), camera(Vec3(2, 2, 3))}, b{unitCube(), camera(Vec3(1, 2, 3))};
    const auto shot = [](Geometry g, const SceneSettings& s) {
        s.store(g);
        PathTracer tracer(std::make_shared<Geometry>(std::move(g)), {}, kSize, kSize, false, RenderDevice::Gpu);
        while (tracer.samples() < 8) tracer.addSample();
        return tracer.onGpu() ? tracer.picture(false).color : std::vector<Vec4>();
    };
    const auto first = shot(a.geometry, a.settings), second = shot(b.geometry, b.settings);
    std::vector<Vec4> one, two;
    {
        std::jthread x([&] { one = shot(a.geometry, a.settings); }), y([&] { two = shot(b.geometry, b.settings); });
    }
    REQUIRE_FALSE(first.empty());
    CHECK(one == first);
    CHECK(two == second);
}

TEST_CASE("render en la tarjeta: si no puede ser, se hace en el procesador y dice por qué", "[gpu]") {
    Geometry g = unitCube();
    camera(Vec3(1, 2, 3)).store(g);
    const auto shot = [&](RenderDevice device, std::string& problem) {
        PathTracer tracer(std::make_shared<Geometry>(g), {}, 32, 32, false, device);
        while (tracer.samples() < 4) tracer.addSample();
        problem = tracer.gpuProblem();
        CHECK(tracer.onGpu() == (device != RenderDevice::Cpu && problem.empty()));
        CHECK_FALSE(tracer.deviceName().empty());
        return tracer.picture(false).color;
    };
    std::string problem;
    const auto cpu = shot(RenderDevice::Cpu, problem);
    CHECK(problem.empty());
    // Automático: aquí puede haber una tarjeta de verdad, un sustituto por software o nada.
    const auto automatic = shot(RenderDevice::Auto, problem);
    if (!problem.empty()) CHECK(automatic == cpu);
    if (!whyNot().empty()) {
        CHECK(shot(RenderDevice::Gpu, problem) == cpu);
        CHECK(problem == whyNot());
    }
}

TEST_CASE("render en la tarjeta: una escena que no cabe se hace en el procesador", "[gpu]") {
    NEEDS_GPU();
    // 137 MB de humo: más de los 128 que Vulkan asegura. Las tarjetas que admiten más, lo calculan.
    Volume v;
    v.size = {330, 330, 330};
    v.voxel = 0.01f;
    v.density.assign(size_t(330) * 330 * 330, 0);
    v.heat.assign(v.density.size(), 0);
    Geometry g;
    g.volumes = {std::make_shared<Volume>(std::move(v))};
    PathTracer tracer(std::make_shared<Geometry>(g), {}, 8, 8, false, RenderDevice::Gpu);
    if (!tracer.onGpu()) {
        INFO(tracer.gpuProblem());
        CHECK(tracer.gpuProblem().find("no cabe") != std::string::npos);
        CHECK(tracer.gpuProblem().find("el humo") != std::string::npos);
    }
    CHECK(tracer.addSample());
}

TEST_CASE("render en la tarjeta: lo que aún no sabe hacer lo deja al procesador y lo dice", "[gpu]") {
    NEEDS_GPU();
    const TempDir dir;
    savePng(Image{2, 1, {255, 255, 255, 255, 255, 255, 255, 0}}, dir.path / "hoja.png");
    const auto problemWith = [&](const auto& change) {
        Geometry g = unitCube();
        SceneSettings s = camera(Vec3(1, 2, 3));
        Material m;
        change(m, s);
        setMaterial(g, m, "all");
        s.store(g);
        PathTracer tracer(std::make_shared<Geometry>(g), {}, 16, 16, false, RenderDevice::Gpu);
        CHECK(tracer.addSample());
        CHECK(tracer.onGpu() == tracer.gpuProblem().empty());
        return tracer.gpuProblem();
    };
    CHECK(problemWith([](Material&, SceneSettings&) {}).empty());
    std::set<std::string> reasons;
    reasons.insert(problemWith([](Material& m, SceneSettings&) { m.skin = 1; }));
    reasons.insert(problemWith([](Material& m, SceneSettings&) { m.hair = 1; }));
    reasons.insert(problemWith([&](Material& m, SceneSettings&) { m.texture = textures::add(dir.path / "hoja.png"); }));
    reasons.insert(problemWith([&](Material&, SceneSettings& s) { s.environment = textures::add(dir.path / "hoja.png"); }));
    CHECK_FALSE(reasons.contains(""));
    CHECK(reasons.size() >= 3);
}
