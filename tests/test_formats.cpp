#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/look.h"
#include "ff/mesh_io.h"
#include "ff/texture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;
using Catch::Matchers::WithinAbs;

namespace {

std::filesystem::path stripes(const TempDir& dir) {
    savePng(Image{2, 1, {255, 0, 0, 255, 0, 0, 255, 255}}, dir.path / "rayas.png");
    return dir.path / "rayas.png";
}

/// Dos cubos: uno rojo metálico con textura y otro verde de vidrio.
Geometry painted(const TempDir& dir) {
    Geometry a = unitCube();
    Material red{Vec3(1, 1, 1), 0.3f, 1, 0, 0};
    red.texture = textures::add(stripes(dir));
    setMaterial(a, red, "all");
    Geometry b = unitCube(Vec3(3, 0, 0));
    setMaterial(b, {Vec3(0, 0.8f, 0.1f), 0.7f, 0, 2, 0.5f}, "all");
    a.append(b);
    return a;
}

template <class T>
std::string bytes(T value) {
    return std::string(reinterpret_cast<const char*>(&value), sizeof value);
}

}  // namespace

TEST_CASE("formatos: cada uno conserva la forma", "[formats]") {
    TempDir dir;
    const std::string ext = GENERATE("obj", "stl", "ply", "glb");
    INFO(ext);
    const Geometry original = torus();
    const auto file = dir.path / ("toro." + ext);
    saveMesh(original, file);
    std::vector<std::string> warnings;
    const Geometry back = loadMesh(file, {.weld = true, .warnings = &warnings});
    CHECK(warnings.empty());
    CHECK(isClosed(back));
    CHECK(back.pointCount() == original.pointCount());
    CHECK_THAT(signedVolume(back), WithinAbs(signedVolume(original), 1e-3));
    CHECK(back.bounds().max.isApprox(original.bounds().max, 1e-5f));
}

TEST_CASE("formatos: la extensión no distingue mayúsculas y una desconocida se explica", "[formats]") {
    TempDir dir;
    saveMesh(unitCube(), dir.path / "a.STL");
    CHECK(loadMesh(dir.path / "a.STL").pointCount() == 8);
    CHECK_THROWS_MATCHES(saveMesh(unitCube(), dir.path / "a.fbx"), CookError, MessageMatches(ContainsSubstring("fbx")));
    dir.write("b.max", "x");
    CHECK_THROWS_MATCHES(loadMesh(dir.path / "b.max"), CookError, MessageMatches(ContainsSubstring("OBJ")));
    dir.write("b.abc", "x");
    CHECK_THROWS_MATCHES(loadMesh(dir.path / "b.abc"), CookError, MessageMatches(ContainsSubstring("Importar Alembic")));
}

TEST_CASE("formatos: OBJ y GLB conservan materiales y texturas", "[formats]") {
    TempDir dir;
    const std::string ext = GENERATE("obj", "glb");
    INFO(ext);
    saveMesh(painted(dir), dir.path / ("dos." + ext));
    if (ext == "glb") std::filesystem::remove(dir.path / "rayas.png");  // va dentro
    std::vector<std::string> warnings;
    const Geometry g = loadMesh(dir.path / ("dos." + ext), {.weld = true, .warnings = &warnings});
    CHECK(warnings.empty());
    const Materials look(g);
    int textured = 0, glass = 0;
    for (size_t f = 0; f < g.primCount(); ++f) {
        const Material m = look.prim(f);
        const float x = g.positions()[size_t(g.prim(f)[0])].x();
        if (x < 1.5f) {
            ++textured;
            REQUIRE(m.texture > 0);
            CHECK(textures::get(m.texture)->sample({0.25f, 0.5f}).isApprox(Vec3(1, 0, 0), 1e-2f));
            CHECK_THAT(m.metal, WithinAbs(1, 1e-3));
            CHECK_THAT(m.roughness, WithinAbs(0.3, 2e-3));
        } else {
            ++glass;
            CHECK(m.texture == 0);
            CHECK((m.color - Vec3(0, 0.8f, 0.1f)).norm() < 0.01f);
            CHECK_THAT(m.glass, WithinAbs(0.5, 1e-3));
            CHECK_THAT(m.emission, WithinAbs(2, 1e-2));
        }
    }
    CHECK(textured > 0);
    CHECK(glass > 0);
    // Las coordenadas de la imagen son las mismas.
    const Geometry original = painted(dir);
    const auto uvOf = [](const Geometry& s, const Vec3& p, int axis) {
        const auto uv = cornerUvs(s);
        for (size_t f = 0; f < s.primCount(); ++f) {
            const auto prim = s.prim(f);
            const auto on = [&](int32_t v) { return std::abs(s.positions()[size_t(v)][axis] - p[axis]) < 1e-4f; };
            if (!std::all_of(prim.begin(), prim.end(), on)) continue;
            for (size_t k = 0; k < prim.size(); ++k)
                if ((s.positions()[size_t(prim[k])] - p).norm() < 1e-4f) return uv[size_t(s.primStarts()[f]) + k];
        }
        return Vec2(-99, -99);
    };
    for (int axis : {0, 1, 2}) {
        const Vec3 p(0.5f, 0.5f, 0.5f);
        CHECK((uvOf(g, p, axis) - uvOf(original, p, axis)).norm() < 1e-3f);
    }
}

TEST_CASE("formatos: el OBJ sin su archivo de materiales se abre con un aviso", "[formats]") {
    TempDir dir;
    dir.write("a.obj", "mtllib no.mtl\nusemtl x\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    std::vector<std::string> warnings;
    CHECK(loadMesh(dir.path / "a.obj", {.warnings = &warnings}).primCount() == 1);
    REQUIRE(warnings.size() == 1);
    CHECK_THAT(warnings[0], ContainsSubstring("no.mtl"));
}

TEST_CASE("formatos: las coordenadas de textura del OBJ se leen también con índices negativos", "[formats]") {
    TempDir dir;
    dir.write("a.obj", "v 0 0 0\nv 2 0 0\nv 0 2 0\nvt 0.1 0.2\nvt 0.9 0.2\nvt 0.1 0.6\nf -3/-3 -2/-2 -1/-1\n");
    const auto uv = cornerUvs(loadMesh(dir.path / "a.obj"));
    REQUIRE(uv.size() == 3);
    CHECK((uv[1] - Vec2(0.9f, 0.2f)).norm() < 1e-4f);
    CHECK((uv[2] - Vec2(0.1f, 0.6f)).norm() < 1e-4f);
    dir.write("b.obj", "v 0 0 0\nv 2 0 0\nv 0 2 0\nvt 0 0\nf 1/1 2/7 3/1\n");
    CHECK_THROWS_MATCHES(loadMesh(dir.path / "b.obj"), CookError, MessageMatches(ContainsSubstring("Línea 5")));
}

TEST_CASE("formatos: STL de texto", "[formats]") {
    TempDir dir;
    dir.write("t.stl", "solid cosa\nfacet normal 0 0 1\n outer loop\n  vertex 0 0 0\n  vertex 1 0 0\n  vertex 0 1 0\n endloop\nendfacet\nendsolid cosa\n");
    const Geometry g = loadMesh(dir.path / "t.stl");
    CHECK(g.primCount() == 1);
    CHECK(g.pointCount() == 3);
}

TEST_CASE("formatos: PLY de texto con colores, y nubes de puntos", "[formats]") {
    TempDir dir;
    dir.write("a.ply", "ply\nformat ascii 1.0\ncomment hola\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                       "property uchar red\nproperty uchar green\nproperty uchar blue\nelement face 1\nproperty list uchar int vertex_indices\n"
                       "end_header\n0 0 0 255 0 0\n1 0 0 255 0 0\n0 1 0 255 0 0\n3 0 1 2\n");
    const Geometry g = loadMesh(dir.path / "a.ply");
    CHECK(g.primCount() == 1);
    CHECK((Materials(g).prim(0).color - Vec3(1, 0, 0)).norm() < 1e-3f);

    std::string cloud = "ply\nformat binary_big_endian 1.0\nelement vertex 2\nproperty double x\nproperty double y\nproperty double z\nend_header\n";
    for (double v : {1., 2., 3., 4., 5., 6.}) {
        std::string b = bytes(v);
        std::reverse(b.begin(), b.end());
        cloud += b;
    }
    dir.write("nube.ply", cloud);
    const Geometry points = loadMesh(dir.path / "nube.ply");
    CHECK(points.primCount() == 0);
    REQUIRE(points.pointCount() == 2);
    CHECK(points.positions()[1] == Vec3(4, 5, 6));
}

TEST_CASE("formatos: una nube de puntos se guarda en PLY con su color", "[formats]") {
    TempDir dir;
    Geometry g = Geometry::fromPoints({{0, 0, 0}, {1, 2, 3}});
    g.points.edit<Vec3>(attr::color) = {Vec3(1, 0, 0), Vec3(0, 0, 1)};
    saveMesh(g, dir.path / "n.ply");
    const Geometry back = loadMesh(dir.path / "n.ply");
    REQUIRE(back.pointCount() == 2);
    REQUIRE(back.points.find<Vec3>(attr::color));
    CHECK((*back.points.find<Vec3>(attr::color))[1] == Vec3(0, 0, 1));
}

TEST_CASE("formatos: GLTF con jerarquía, datos aparte y tiras", "[formats]") {
    TempDir dir;
    std::string data;
    for (float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f}) data += bytes(v);
    for (uint16_t i : {0, 1, 2, 3}) data += bytes(i);
    dir.write("datos con espacio.bin", data);
    dir.write("a.gltf", R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
        "nodes":[{"translation":[10,0,0],"children":[1]},{"mesh":0,"scale":[2,2,2],"rotation":[0,0,0.70710678,0.70710678]}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"mode":5}]}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5123,"count":4,"type":"SCALAR"}],
        "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":8}],
        "buffers":[{"uri":"datos%20con%20espacio.bin","byteLength":56}]})");
    const Geometry g = loadMesh(dir.path / "a.gltf");
    CHECK(g.primCount() == 2);
    CHECK(g.pointCount() == 4);
    const Bounds b = g.bounds();
    CHECK(b.min.isApprox(Vec3(8, 0, 0), 1e-4f));
    CHECK(b.max.isApprox(Vec3(10, 2, 0), 1e-4f));
    CHECK(pointNormals(g)[0].z() > 0.99f);  // las tiras alternan el sentido, y se corrige
}

TEST_CASE("formatos: un archivo cortado o absurdo da un error, no un fallo", "[formats]") {
    TempDir dir;
    const std::string ext = GENERATE("obj", "stl", "ply", "glb");
    INFO(ext);
    saveMesh(painted(dir), dir.path / ("bien." + ext));
    const std::string good = readFile(dir.path / ("bien." + ext));
    const auto attempt = [&](const std::string& content) {
        dir.write("mal." + ext, content);
        try {
            loadMesh(dir.path / ("mal." + ext));
        } catch (const CookError&) {
        }
    };
    for (size_t cut = 0; cut < good.size(); cut += std::max<size_t>(good.size() / 60, 1)) attempt(good.substr(0, cut));
    uint32_t random = 12345;
    for (int i = 0; i < 400; ++i) {
        std::string bad = good;
        for (int k = 0; k < 3; ++k) {
            random = random * 1664525 + 1013904223;
            bad[(random >> 8) % bad.size()] = char(random >> 3);
        }
        attempt(bad);
    }
    SUCCEED();
}

TEST_CASE("formatos: el eje vertical se puede cambiar al importar", "[formats]") {
    TempDir dir;
    saveMesh(Geometry::fromPolygons({{0, 0, 0}, {1, 0, 0}, {0, 0, 5}}, {0, 3}, {0, 1, 2}), dir.path / "z.stl");
    const Geometry g = loadMesh(dir.path / "z.stl", {.zUp = true});
    CHECK(g.bounds().max.isApprox(Vec3(1, 5, 0), 1e-5f));
}

TEST_CASE("formatos: el nodo de importar lee todos y ajusta el tamaño sin mover la textura", "[formats]") {
    TempDir dir;
    saveMesh(painted(dir), dir.path / "dos.glb");
    Bench b;
    const Geometry g = b.geometry(b.add("import_obj", {{"path", toUtf8(dir.path / "dos.glb")}, {"fit", true}}));
    CHECK_THAT(g.bounds().size().maxCoeff(), WithinAbs(2, 1e-4));
    float most = 0;
    for (const Vec2& uv : cornerUvs(g)) most = std::max(most, uv.maxCoeff());
    CHECK(most > 0.4f);
}

TEST_CASE("formatos: un PLY con dos listas de puntos o números imposibles se rechaza", "[formats]") {
    TempDir dir;
    const auto two = dir.write("dos.ply", "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                                          "element vertex 1\nproperty float x\nproperty uchar red\nelement face 1\n"
                                          "property list uchar int vertex_indices\nend_header\n0 0 0\n1 0 0\n0 1 0\n5 200\n3 0 1 2\n");
    CHECK_THROWS_AS(loadMesh(two), CookError);
    const auto odd = dir.write("nan.ply", "ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\nproperty float y\nproperty float z\nend_header\n0 nan 0\n");
    CHECK_THROWS_AS(loadMesh(odd), CookError);
}

TEST_CASE("formatos: un GLTF no puede repetir un objeto en dos sitios", "[formats]") {
    TempDir dir;
    std::string nodes;
    for (int i = 0; i < 30; ++i) nodes += "{\"children\":[" + std::to_string(i + 1) + "," + std::to_string(i + 1) + "]},";
    const auto path = dir.write("bomba.gltf", "{\"asset\":{\"version\":\"2.0\"},\"scenes\":[{\"nodes\":[0]}],\"nodes\":[" + nodes + "{}]}");
    CHECK_THROWS_AS(loadMesh(path), CookError);
}

TEST_CASE("formatos: el metal se conserva en GLB aunque haya imagen de rugosidad", "[formats]") {
    TempDir dir;
    savePng(Image{1, 1, {64, 64, 64, 255}}, dir.path / "gris.png");
    Geometry g = unitCube();
    Material m{Vec3(1, 1, 1), 1, 1, 0, 0};
    m.roughTexture = textures::add(dir.path / "gris.png");
    setMaterial(g, m, "all");
    saveMesh(g, dir.path / "a.glb");
    const Material back = Materials(loadMesh(dir.path / "a.glb")).prim(0);
    CHECK_THAT(back.metal, WithinAbs(1, 1e-3));
    CHECK_THAT(textures::get(back.roughTexture)->sample({0.5f, 0.5f}).y(), WithinAbs(64 / 255., 1e-3));
}

TEST_CASE("formatos: muchos colores van en los puntos del GLB, no en miles de materiales", "[formats]") {
    TempDir dir;
    Bench b;
    Geometry g = b.geometry(b.add("grid", {{"rows", 30}, {"columns", 30}}));
    std::vector<Material> all;
    std::vector<int32_t> which;
    for (size_t f = 0; f < g.primCount(); ++f) {
        all.push_back({Vec3(float(f % 30) / 30, float(f / 30) / 30, 0.5f), 0.4f, 0, 0, 0});
        which.push_back(int32_t(f));
    }
    setMaterials(g, all, which);
    saveMesh(g, dir.path / "a.glb");
    const std::string raw = readFile(dir.path / "a.glb");
    CHECK(raw.find("COLOR_0") != std::string::npos);
    CHECK(raw.size() < 200'000);
    const Geometry back = loadMesh(dir.path / "a.glb");
    REQUIRE(back.primCount() == 2 * g.primCount());
    const Materials look(back);
    for (size_t f = 0; f < back.primCount(); ++f) {
        REQUIRE((look.prim(f).color - all[f / 2].color).norm() < 0.01f);
        REQUIRE_THAT(look.prim(f).roughness, WithinAbs(0.4, 1e-3));
    }
}

TEST_CASE("formatos: el relieve de otros programas no se toma por metros", "[formats]") {
    TempDir dir;
    savePng(Image{1, 1, {90, 90, 90, 255}}, dir.path / "relieve.png");
    savePng(Image{1, 1, {128, 128, 255, 255}}, dir.path / "normal.png");
    dir.write("a.mtl", "# Blender\nnewmtl a\nmap_Bump -bm 1.000000 relieve.png\nnewmtl b\nmap_Bump -bm 1.000000 normal.png\n");
    const auto path = dir.write("a.obj", "mtllib a.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nusemtl a\nf 1 2 3\nusemtl b\nf 2 4 3\n");
    std::vector<std::string> warnings;
    const Geometry g = loadMesh(path, {.warnings = &warnings});
    const Materials look(g);
    CHECK(look.prim(0).bumpTexture > 0);
    CHECK_THAT(look.prim(0).bump, WithinAbs(0.01, 1e-5));
    CHECK(look.prim(1).bumpTexture == 0);
    CHECK(look.prim(1).normalTexture > 0);
    CHECK(warnings.empty());
}

TEST_CASE("formatos: el mapa de normales se conserva en OBJ y GLB", "[formats]") {
    TempDir dir;
    savePng(Image{1, 1, {128, 200, 230, 255}}, dir.path / "normal.png");
    Geometry g = unitCube();
    Material m;
    m.normalTexture = textures::add(dir.path / "normal.png");
    m.normalAmount = 0.5f;
    setMaterial(g, m, "all");
    // Lo que no tenía material sigue con la fuerza normal, no con cero.
    Geometry both = unitCube(Vec3(3, 0, 0));
    both.append(g);
    CHECK(Materials(both).prim(0).normalTexture == 0);
    const std::string ext = GENERATE("obj", "glb");
    INFO(ext);
    saveMesh(g, dir.path / ("a." + ext));
    const Geometry read = loadMesh(dir.path / ("a." + ext));
    const Material back = Materials(read).prim(0);
    REQUIRE(back.normalTexture > 0);
    CHECK(back.normalAmount == 0.5f);
    CHECK(textures::get(back.normalTexture)->image().rgba == std::vector<uint8_t>{128, 200, 230, 255});
}

TEST_CASE("formatos: USD lleva caras, materiales e imágenes", "[formats]") {
    TempDir dir;
    saveMesh(painted(dir), dir.path / "dos.usda");
    const std::string text = readFile(dir.path / "dos.usda");
    CHECK(text.starts_with("#usda 1.0"));
    CHECK_THAT(text, ContainsSubstring("int[] faceVertexCounts = [4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4]"));
    CHECK_THAT(text, ContainsSubstring("asset inputs:file = @rayas.png@"));
    CHECK_THAT(text, ContainsSubstring("def GeomSubset \"parte_2\""));
    CHECK_THAT(text, ContainsSubstring("texCoord2f[] primvars:st"));
    CHECK_THAT(text, ContainsSubstring("float inputs:opacity = 0.5"));
    CHECK_THROWS_AS(saveMesh(Geometry(), dir.path / "nada.usda"), CookError);

    // Una nube de puntos también se guarda.
    const Geometry cloud = Geometry::fromPolygons({{0, 0, 0}, {1, 2, 3}}, {0}, {});
    saveMesh(cloud, dir.path / "nube.usda");
    CHECK_THAT(readFile(dir.path / "nube.usda"), ContainsSubstring("def Points"));
}

TEST_CASE("formatos: exportar a OBJ no pisa las imágenes de al lado", "[formats]") {
    TempDir dir;
    saveMesh(painted(dir), dir.path / "a.glb");
    const Geometry g = loadMesh(dir.path / "a.glb");
    dir.write("silla_textura1.png", "mía");
    saveMesh(g, dir.path / "silla.obj");
    saveMesh(g, dir.path / "silla.obj");
    CHECK(readFile(dir.path / "silla_textura1.png") == "mía");
    CHECK(std::filesystem::exists(dir.path / "silla_textura2.png"));
    CHECK_FALSE(std::filesystem::exists(dir.path / "silla_textura3.png"));
}

TEST_CASE("formatos: al cambiar los materiales se vuelve a leer la malla", "[formats]") {
    TempDir dir;
    dir.write("a.mtl", "newmtl m\nKd 1 0 0\n");
    const auto path = dir.write("a.obj", "mtllib a.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl m\nf 1 2 3\n");
    Bench b;
    const NodeId in = b.add("import_obj", {{"path", toUtf8(path)}});
    CHECK(Materials(b.geometry(in)).prim(0).color.x() == 1);
    CHECK(b.cook(in).reports.at(in).cached);
    dir.write("a.mtl", "newmtl m\nKd 0 1 0.5\n");
    CHECK(Materials(b.geometry(in)).prim(0).color.x() == 0);
}
