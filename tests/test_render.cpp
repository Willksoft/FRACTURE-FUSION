#include "cook_helpers.h"

#include "ff/look.h"
#include "ff/render/offscreen.h"
#include "ff/texture.h"
#include "ff/voronoi.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <set>

using namespace ff;
using namespace fftest;
using Catch::Matchers::WithinAbs;

namespace {

Vec3 normalOf(const RenderVertex& v) { return Vec3(v.normal[0], v.normal[1], v.normal[2]) / 32767.f; }
Vec3 positionOf(const RenderVertex& v) { return Vec3(v.position[0], v.position[1], v.position[2]); }

Vec2d project(const OrbitCamera& camera, float aspect, const Vec3& p) {
    const Vec4 clip = camera.projection(aspect) * camera.view() * Vec4(p.x(), p.y(), p.z(), 1);
    return Vec2d(clip.x() / clip.w(), clip.y() / clip.w());
}

/// Compartido entre pruebas; nullptr si el equipo no tiene Vulkan.
OffscreenRenderer* vulkan() {
    static std::unique_ptr<OffscreenRenderer> renderer = []() -> std::unique_ptr<OffscreenRenderer> {
        try {
            return std::make_unique<OffscreenRenderer>(true);
        } catch (const VulkanError& e) {
            WARN(e.what());
            return nullptr;
        }
    }();
    return renderer.get();
}

#define NEEDS_VULKAN()                                       \
    OffscreenRenderer* renderer = vulkan();                  \
    if (!renderer) {                                         \
        REQUIRE(std::getenv("FF_REQUIRE_VULKAN") == nullptr); \
        SKIP("Este equipo no tiene Vulkan");                 \
    }

bool sameColor(const uint8_t* a, const uint8_t* b, int tolerance = 12) {
    for (int k = 0; k < 3; ++k)
        if (std::abs(int(a[k]) - int(b[k])) > tolerance) return false;
    return true;
}

}  // namespace

TEST_CASE("render: la cámara mira al objetivo y coloca bien los ejes", "[render]") {
    OrbitCamera c;
    c.target = Vec3(1, 2, 3);
    c.yaw = 0;
    c.pitch = 0;
    CHECK(project(c, 1.5f, c.target).norm() < 1e-5);
    CHECK(project(c, 1.5f, c.target + Vec3(0, 1, 0)).y() < 0);  // arriba es -Y en Vulkan
    CHECK(project(c, 1.5f, c.target + Vec3(1, 0, 0)).x() > 0);
    CHECK_THAT((c.position() - c.target).norm(), WithinAbs(c.distance, 1e-4));
}

TEST_CASE("render: la vista puede mirar por la cámara de la escena", "[render]") {
    SceneSettings scene;
    CHECK(!OrbitCamera::of(scene));
    scene.hasCamera = true;
    scene.camera = Vec3(2, 1.5f, -4), scene.target = Vec3(-1, 0.5f, 1), scene.fov = 30;
    const auto c = OrbitCamera::of(scene);
    REQUIRE(c);
    CHECK((c->position() - scene.camera).norm() < 1e-4);
    CHECK(project(*c, 1.5f, scene.target).norm() < 1e-4);
    CHECK_THAT(c->fov, WithinAbs(kPi / 6, 1e-5));
    // Al inclinarse a la derecha, lo que estaba arriba se va a la izquierda.
    scene.roll = 20;
    CHECK(project(*OrbitCamera::of(scene), 1.5f, scene.target + Vec3(0, 1, 0)).x() < -0.05);
    scene.target = scene.camera;
    CHECK(!OrbitCamera::of(scene));

    const ViewArea wide = viewArea(800, 800, {.aspect = 2}), tall = viewArea(800, 200, {.aspect = 2}), all = viewArea(800, 200, {});
    CHECK((wide.x == 0 && wide.y == 200 && wide.width == 800 && wide.height == 400));
    CHECK((tall.x == 200 && tall.y == 0 && tall.width == 400 && tall.height == 200));
    CHECK((all.width == 800 && all.height == 200));
}

TEST_CASE("render: la cámara no se da la vuelta al pasar por la vertical", "[render]") {
    OrbitCamera c;
    c.orbit(0, 100);
    CHECK(c.pitch < float(kPi / 2));
    CHECK(c.view().allFinite());
    CHECK(project(c, 1, c.target).norm() < 1e-4);
    for (int i = 0; i < 500; ++i) c.dolly(0.5f);
    CHECK(c.distance > 0);
    for (int i = 0; i < 500; ++i) c.dolly(2.f);
    CHECK(std::isfinite(c.distance));
    CHECK(c.projection(1).allFinite());
}

TEST_CASE("render: encuadrar deja todo el objeto a la vista", "[render]") {
    Bounds b;
    b.expand(Vec3(10, 0, 0));
    b.expand(Vec3(14, 1, 30));
    for (float aspect : {0.4f, 1.f, 2.5f}) {
        OrbitCamera c;
        c.frame(b, aspect);
        for (int i = 0; i < 8; ++i) {
            const Vec3 corner(i & 1 ? b.max.x() : b.min.x(), i & 2 ? b.max.y() : b.min.y(), i & 4 ? b.max.z() : b.min.z());
            CHECK(project(c, aspect, corner).cwiseAbs().maxCoeff() < 1.0);
        }
    }
    OrbitCamera c;
    const float before = c.distance;
    c.frame(Bounds{}, 1);  // nada que encuadrar
    CHECK(c.distance == before);
}

TEST_CASE("render: una caja tiene aristas duras y una esfera, normales suaves", "[render]") {
    const RenderMesh box = buildRenderMesh(unitCube());
    CHECK(box.triangles.size() == 36);
    CHECK(box.lines.size() == 24);
    CHECK(box.points.empty());
    for (const auto& v : box.triangles) CHECK_THAT(normalOf(v).cwiseAbs().maxCoeff(), WithinAbs(1.0, 1e-3));

    Bench b;
    const RenderMesh ball = buildRenderMesh(b.geometry(b.add("sphere")));
    for (const auto& v : ball.triangles) CHECK(normalOf(v).dot(positionOf(v)) > 0.995f);
}

TEST_CASE("render: el interior de la fractura se distingue del exterior", "[render]") {
    const Geometry broken = voronoiFracture(unitCube(), std::vector<Vec3>{Vec3(-0.25f, 0, 0), Vec3(0.25f, 0, 0)});
    const RenderMesh mesh = buildRenderMesh(broken);
    for (const auto& v : mesh.triangles) {
        const bool interior = std::abs(normalOf(v).x()) > 0.9f && std::abs(v.position[0]) < 1e-5f;
        CHECK((v.color[0] > v.color[2] + 60) == interior);  // naranja solo por dentro
    }
    // Cada mitad es una caja: todas sus aristas son paralelas a un eje. No deben
    // verse las diagonales de la triangulación ni faltar tramos.
    float length = 0;
    for (size_t i = 0; i < mesh.lines.size(); i += 2) {
        const Vec3 edge = positionOf(mesh.lines[i + 1]) - positionOf(mesh.lines[i]);
        CHECK_THAT(edge.cwiseAbs().maxCoeff(), WithinAbs(edge.norm(), 1e-5));
        length += edge.norm();
    }
    CHECK_THAT(length, WithinAbs(2 * (8 * 1 + 4 * 0.5), 1e-4));
}

TEST_CASE("render: cada pieza tiene su color", "[render]") {
    Bench b;
    const Geometry broken = b.geometry(b.add("voronoi_fracture", {{"pieces", 12}}, {b.add("box")}));
    std::set<std::array<uint8_t, 3>> colors;
    for (const auto& v : buildRenderMesh(broken, {.color = ColorMode::Pieces}).triangles)
        colors.insert({v.color[0], v.color[1], v.color[2]});
    CHECK(colors.size() >= 10);
}

TEST_CASE("render: los puntos sin caras se dibujan como puntos", "[render]") {
    Bench b;
    const RenderMesh mesh = buildRenderMesh(b.geometry(b.add("scatter", {{"count", 20}}, {b.add("box")})));
    CHECK(mesh.points.size() == 20);
    CHECK(mesh.triangles.empty());
    CHECK(mesh.bounds.valid());
    CHECK_FALSE(buildRenderMesh(Geometry{}).bounds.valid());
}

TEST_CASE("render: la imagen muestra el objeto sobre el fondo", "[render]") {
    NEEDS_VULKAN();
    Bench b;
    const RenderMesh mesh = buildRenderMesh(b.geometry(b.add("sphere")));
    OrbitCamera camera;
    camera.frame(mesh.bounds, 1.5f);
    const Image empty = renderer->render({}, camera, 300, 200, {.grid = false});
    const Image image = renderer->render(mesh, camera, 300, 200, {.grid = false});
    REQUIRE(image.rgba.size() == 300 * 200 * 4);
    CHECK_FALSE(sameColor(image.pixel(150, 100), empty.pixel(150, 100)));
    for (auto [x, y] : {std::pair{2, 2}, {297, 2}, {2, 197}, {297, 197}})
        CHECK(sameColor(image.pixel(x, y), empty.pixel(x, y), 2));

    int covered = 0;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 300; ++x) covered += !sameColor(image.pixel(x, y), empty.pixel(x, y), 6);
    // Se encuadra la caja que envuelve la esfera, así que esta ocupa algo menos.
    CHECK(covered > 300 * 200 / 8);
    CHECK(covered < 300 * 200 / 2);
}

TEST_CASE("render: las caras se ven por fuera y tapan lo que hay detrás", "[render]") {
    NEEDS_VULKAN();
    // Dos cubos en fila: solo debe verse el color del que está delante.
    Geometry g = unitCube(Vec3(0, 0, 2));
    g.append(unitCube(Vec3(0, 0, -2)));
    g.prims.edit<int32_t>(attr::inside) = std::vector<int32_t>{0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1};
    OrbitCamera camera;
    camera.yaw = 0;
    camera.pitch = 0;
    camera.distance = 12;
    const auto isOrange = [&] {
        const Image image = renderer->render(buildRenderMesh(g), camera, 64, 64, {.grid = false});
        const uint8_t* p = image.pixel(32, 32);
        return p[0] > p[2] + 40;
    };
    CHECK_FALSE(isOrange());
    camera.yaw = float(kPi);
    CHECK(isOrange());
}

TEST_CASE("render: las opciones de vista cambian la imagen", "[render]") {
    NEEDS_VULKAN();
    const RenderMesh mesh = buildRenderMesh(unitCube());
    OrbitCamera camera;
    const auto shot = [&](ViewOptions o) { return renderer->render(mesh, camera, 200, 200, o).rgba; };
    CHECK(shot({.wireframe = true, .grid = false}) != shot({.wireframe = false, .grid = false}));
    CHECK(shot({.wireframe = false, .grid = true}) != shot({.wireframe = false, .grid = false}));
}

TEST_CASE("render: admite tamaños extremos y rechaza los imposibles", "[render]") {
    NEEDS_VULKAN();
    CHECK(renderer->render({}, OrbitCamera{}, 1, 1).rgba.size() == 4);
    CHECK(renderer->render(buildRenderMesh(unitCube()), OrbitCamera{}, 1201, 3).width == 1201);
    CHECK_THROWS_AS(renderer->render({}, OrbitCamera{}, 0, 100), VulkanError);
    CHECK_THROWS_AS(renderer->render({}, OrbitCamera{}, 1000000, 100), VulkanError);
}

TEST_CASE("render: guardar la imagen produce un PNG", "[render]") {
    TempDir dir;
    savePng({2, 1, {255, 0, 0, 255, 0, 255, 0, 255}}, dir.path / "ñ.png");
    std::ifstream file(dir.path / "ñ.png", std::ios::binary);
    char head[4] = {};
    file.read(head, 4);
    CHECK(std::string(head + 1, 3) == "PNG");
    CHECK_THROWS(savePng({1, 1, {0, 0, 0, 0}}, dir.path / "no" / "a.png"));
}

TEST_CASE("render: la malla lleva las coordenadas y la capa de su imagen", "[render]") {
    TempDir dir;
    savePng({1, 1, {255, 0, 0, 255}}, dir.path / "r.png");
    savePng({1, 1, {0, 0, 255, 255}}, dir.path / "a.png");
    const auto with = [&](const char* file, Vec3 at) {
        Geometry g = unitCube(at);
        Material m;
        m.texture = textures::add(dir.path / file);
        setMaterial(g, m, "all");
        return g;
    };
    Geometry g = with("r.png", Vec3(0, 0, 0));
    g.append(with("a.png", Vec3(2, 0, 0)));
    g.append(unitCube(Vec3(4, 0, 0)));
    const RenderMesh mesh = buildRenderMesh(g);
    REQUIRE(mesh.textures.size() == 2);
    std::set<int> layers;
    float widest = 0;
    for (const RenderVertex& v : mesh.triangles) {
        layers.insert(v.normal[3]);
        if (v.normal[3] == 1) widest = std::max(widest, v.uv[0]);
    }
    CHECK(layers == std::set<int>{0, 1, 2});
    CHECK_THAT(widest, WithinAbs(0.5, 1e-5));
    CHECK(buildRenderMesh(g, {.color = ColorMode::Pieces}).textures.empty());
}

TEST_CASE("render: la vista 3D enseña las imágenes de los materiales", "[render]") {
    NEEDS_VULKAN();
    TempDir dir;
    savePng({2, 1, {255, 0, 0, 255, 0, 0, 255, 255}}, dir.path / "dos.png");
    savePng({3, 5, std::vector<uint8_t>(60, 255)}, dir.path / "blanca.png");  // otro tamaño, no potencia de dos
    Bench b;
    Geometry g = b.geometry(b.add("uv", {{"mode", std::string("box")}, {"fit", true}}, {b.add("box")}));
    Material m;
    m.color = Vec3(1, 1, 1);
    m.texture = textures::add(dir.path / "blanca.png");
    Geometry other = unitCube(Vec3(0, 5, 0));
    setMaterial(other, m, "all");
    m.texture = textures::add(dir.path / "dos.png");
    setMaterial(g, m, "all");
    other.append(g);
    OrbitCamera camera;
    camera.target = Vec3(0, 0, 0);
    camera.yaw = camera.pitch = 0;
    camera.distance = 3;
    const Image im = renderer->render(buildRenderMesh(other), camera, 64, 64, {.grid = false});
    const uint8_t *left = im.pixel(26, 32), *right = im.pixel(38, 32);
    CHECK(left[0] > left[2] + 60);
    CHECK(right[2] > right[0] + 60);
}

TEST_CASE("render: la vista 3D usa los mapas de normales", "[render]") {
    NEEDS_VULKAN();
    TempDir dir;
    savePng({1, 1, {210, 128, 220, 255}}, dir.path / "derecha.png");
    savePng({1, 1, {128, 210, 220, 255}}, dir.path / "arriba.png");
    Bench b;
    const Geometry g = b.geometry(b.add("uv", {{"mode", std::string("box")}, {"fit", true}}, {b.add("box")}));
    // Lo mismo que se vería con la cara inclinada de verdad.
    const auto look = [&](const char* file, const Vec3& tilt) {
        Geometry shown = g;
        if (file) {
            Material m;
            m.normalTexture = textures::add(dir.path / file);
            setMaterial(shown, m, "all");
        }
        RenderMesh mesh = buildRenderMesh(shown);
        if (!file)
            for (RenderVertex& v : mesh.triangles)
                if (v.normal[2] > 30000)
                    for (int k = 0; k < 3; ++k) v.normal[k] = int16_t(tilt.normalized()[k] * 32767);
        OrbitCamera camera;
        camera.target = Vec3(0, 0, 0);
        camera.yaw = camera.pitch = 0;
        camera.distance = 3;
        const Image im = renderer->render(mesh, camera, 64, 64, {.grid = false});
        return std::array<uint8_t, 4>{im.pixel(32, 32)[0], im.pixel(32, 32)[1], im.pixel(32, 32)[2], im.pixel(32, 32)[3]};
    };
    const auto plain = look(nullptr, Vec3(0, 0, 1));
    const auto right = look("derecha.png", Vec3(0, 0, 1)), up = look("arriba.png", Vec3(0, 0, 1));
    CHECK(sameColor(right.data(), look(nullptr, Vec3(82, 0, 92)).data(), 3));
    CHECK(sameColor(up.data(), look(nullptr, Vec3(0, 82, 92)).data(), 3));
    CHECK_FALSE(sameColor(right.data(), plain.data(), 3));
    CHECK(right[3] == 255);
}

TEST_CASE("render: la pintura cambia el color de cada punto y tapa la imagen", "[render]") {
    TempDir dir;
    savePng({1, 1, {255, 0, 0, 255}}, dir.path / "r.png");
    Geometry g = unitCube();
    Material m;
    m.color = Vec3(1, 1, 1);
    setMaterial(g, m, "all");
    Geometry painted = g;
    auto& amounts = painted.points.edit<float>(attr::paintAmount);
    auto& colors = painted.points.edit<Vec3>(attr::paint);
    // Los puntos de la izquierda, verdes del todo; uno, con un valor imposible.
    for (size_t i = 0; i < amounts.size(); ++i) {
        amounts[i] = i % 2 == 0 ? 1.f : 0.f;
        colors[i] = Vec3(0, amounts[i], 0);
    }
    amounts[1] = std::nanf("");
    const RenderMesh before = buildRenderMesh(g), after = buildRenderMesh(painted);
    REQUIRE(before.triangles.size() == after.triangles.size());
    for (size_t i = 0; i < after.triangles.size(); ++i) {
        const RenderVertex& v = after.triangles[i];
        if (v.position[0] > 0) CHECK(std::equal(v.color, v.color + 4, before.triangles[i].color));
        else CHECK((v.color[0] == 0 && v.color[1] == 255 && v.color[2] == 0));
    }
    // Por piezas no se ve la pintura.
    const RenderMesh pieces = buildRenderMesh(painted, {.color = ColorMode::Pieces});
    CHECK(pieces.triangles[0].color[0] == buildRenderMesh(g, {.color = ColorMode::Pieces}).triangles[0].color[0]);

    NEEDS_VULKAN();
    m.texture = textures::add(dir.path / "r.png");
    setMaterial(painted, m, "all");
    OrbitCamera camera;
    camera.target = Vec3(0, 0, 0);
    camera.yaw = camera.pitch = 0;
    camera.distance = 3;
    const Image im = renderer->render(buildRenderMesh(painted), camera, 64, 64, {.grid = false});
    const uint8_t *left = im.pixel(21, 32), *right = im.pixel(42, 32);
    CHECK(left[1] > left[0] + 60);
    CHECK(right[0] > right[1] + 60);
}

TEST_CASE("render: la vista 3D se rodea de la fotografía y recorta lo transparente", "[render]") {
    NEEDS_VULKAN();
    const TempDir dir;
    Image halves{64, 32, {}};  // roja hacia -Z, azul hacia +Z
    for (int i = 0; i < 64 * 32; ++i)
        for (int v : {i % 64 >= 16 && i % 64 < 48 ? 220 : 10, 10, i % 64 >= 16 && i % 64 < 48 ? 10 : 220, 255}) halves.rgba.push_back(uint8_t(v));
    savePng(halves, dir.path / "dos.png");
    savePng({2, 1, {255, 255, 255, 255, 255, 255, 255, 0}}, dir.path / "hoja.png");
    Bench b;
    Geometry g = b.geometry(b.add("uv", {{"mode", std::string("plane")}, {"axis", std::string("z")}, {"fit", true}}, {b.add("box", {{"size", Vec3(1, 1, 0.01f)}})}));
    Material m;
    m.color = Vec3(1, 1, 1);
    m.texture = textures::add(dir.path / "hoja.png");
    setMaterial(g, m, "all");
    SceneSettings scene;
    scene.environment = textures::add(dir.path / "dos.png");
    scene.sky = 0.5f;
    scene.store(g);
    const RenderMesh mesh = buildRenderMesh(g);
    REQUIRE(mesh.panorama.size() == 2);
    CHECK(buildRenderMesh(g).panorama == mesh.panorama);  // no se prepara otra vez en cada fotograma
    OrbitCamera camera;
    camera.target = Vec3(0, 0, 0);
    camera.yaw = camera.pitch = 0;  // mira hacia -Z
    camera.distance = 3;
    const Image im = renderer->render(mesh, camera, 64, 64, {.grid = false});
    const auto red = [&](int x, int y) { return im.pixel(x, y)[0] > im.pixel(x, y)[2] + 40; };
    CHECK(red(2, 32));         // el fondo
    CHECK(red(36, 32));        // la mitad recortada deja verlo
    CHECK_FALSE(red(26, 32));  // la cara de este lado recibe la luz azul de detrás de la cámara
    CHECK(im.pixel(26, 32)[2] > im.pixel(26, 32)[0] + 20);
}

TEST_CASE("render: Vulkan no da ningún aviso de uso incorrecto", "[render]") {
    // Las pruebas anteriores comparten dispositivo; aquí se revisa todo lo que han hecho.
    NEEDS_VULKAN();
    renderer->render(buildRenderMesh(torus()), OrbitCamera{}, 128, 128, {.wireframe = true});
    Bench b;
    renderer->render(buildRenderMesh(b.geometry(b.add("scatter", {}, {b.add("box")}))), OrbitCamera{}, 128, 128);
    if (!renderer->validating()) {
        REQUIRE(std::getenv("FF_REQUIRE_VULKAN") == nullptr);
        SKIP("Las capas de validación no están instaladas");
    }
    for (const auto& message : renderer->validationMessages()) FAIL_CHECK(message);
}

TEST_CASE("el humo tapa lo de detrás y el fuego brilla", "[render]") {
    NEEDS_VULKAN();
    const auto cloud = [](float density, uint8_t heat) {
        Volume v;
        v.size = {16, 16, 16};
        v.voxel = 0.125f;
        v.origin = Vec3::Constant(-1);
        v.density.assign(4096, 65535);
        v.heat.assign(4096, heat);
        v.densityScale = density;
        v.color = Vec3(1, 1, 1);
        Geometry g;
        g.volumes = {std::make_shared<Volume>(v)};
        return buildRenderMesh(g);
    };
    OrbitCamera camera;
    const RenderMesh thick = cloud(5, 0), thin = cloud(0, 0), hot = cloud(0, 255);
    CHECK(thick.bounds.size().isApprox(Vec3::Constant(2)));
    camera.frame(thick.bounds, 1);
    const ViewOptions plain{false, false};
    const Image empty = renderer->render(RenderMesh{}, camera, 64, 64, plain), smoke = renderer->render(thick, camera, 64, 64, plain),
                nothing = renderer->render(thin, camera, 64, 64, plain), fire = renderer->render(hot, camera, 64, 64, plain);
    CHECK(smoke.pixel(32, 32)[1] > empty.pixel(32, 32)[1] + 40);
    CHECK(sameColor(smoke.pixel(1, 1), empty.pixel(1, 1), 2));
    CHECK(nothing.rgba == empty.rgba);
    CHECK(fire.pixel(32, 32)[0] > 240);
    // Un objeto delante no queda tapado; uno detrás, sí.
    const auto wallAt = [&](float side) {
        Bench b;
        const Vec3 toCamera = camera.position().normalized();
        RenderMesh m = buildRenderMesh(b.geometry(b.add("box", {{"center", Vec3(toCamera * side)}, {"size", Vec3(0.5f, 0.5f, 0.5f)}})));
        const Image alone = renderer->render(m, camera, 64, 64, plain);
        m.volumes = thick.volumes;
        return sameColor(renderer->render(m, camera, 64, 64, plain).pixel(32, 32), alone.pixel(32, 32), 3);
    };
    CHECK(wallAt(2.3f));
    CHECK_FALSE(wallAt(-2.3f));
    for (const auto& m : renderer->validationMessages()) FAIL_CHECK(m);
}
