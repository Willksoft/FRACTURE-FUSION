#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/look.h"
#include "ff/texture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

/// Imagen de 2×2: rojo y verde arriba, azul y blanco abajo.
std::filesystem::path fourColors(const TempDir& dir, const char* name = "cuatro.png") {
    Image im{2, 2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}};
    savePng(im, dir.path / name);
    return dir.path / name;
}

bool close(const Vec2& a, const Vec2& b, float tolerance = 1e-4f) { return (a - b).norm() < tolerance; }

/// Coordenada de la textura en un lugar de la superficie, buscando su cara.
Vec2 uvAt(const Geometry& g, const Vec3& p) {
    const TextureMap map(g);
    const TriMesh m = triangulate(g);
    float best = 1e9f;
    Vec2 uv(1e9f, 1e9f);
    for (size_t t = 0; t < m.tris.size(); ++t) {
        const Vec3 a = m.points[size_t(m.tris[t][0])].cast<float>(), b = m.points[size_t(m.tris[t][1])].cast<float>(),
                   c = m.points[size_t(m.tris[t][2])].cast<float>();
        const Vec3 n = (b - a).cross(c - a);
        const float area = n.squaredNorm();
        if (area < 1e-14f) continue;
        const float u = (p - a).cross(c - a).dot(n) / area, v = (b - a).cross(p - a).dot(n) / area;
        const float off = std::abs((p - a).dot(n)) / std::sqrt(area) + std::max({-u, -v, u + v - 1, 0.f});
        if (off >= best) continue;
        best = off;
        const Vec3 rest = map.rest(m.tris[t][0]) * (1 - u - v) + map.rest(m.tris[t][1]) * u + map.rest(m.tris[t][2]) * v;
        uv = map.at(size_t(m.sourcePrim[t]), rest);
    }
    REQUIRE(best < 1e-3f);
    return uv;
}

}  // namespace

TEST_CASE("imagen: se guarda y se vuelve a leer igual", "[textures]") {
    TempDir dir;
    const Image back = loadImage(fourColors(dir));
    CHECK(back.width == 2);
    CHECK(back.height == 2);
    CHECK(back.rgba == std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255});
    CHECK_THROWS_MATCHES(loadImage(dir.write("mala.png", "esto no es una imagen")), std::runtime_error,
                         MessageMatches(ContainsSubstring("mala.png")));
    CHECK_THROWS_MATCHES(loadImage(dir.path / "nada.png"), std::runtime_error, MessageMatches(ContainsSubstring("No existe")));
}

TEST_CASE("textura: el origen está abajo a la izquierda y se repite", "[textures]") {
    TempDir dir;
    const int32_t id = textures::add(fourColors(dir));
    REQUIRE(id > 0);
    CHECK(textures::add(dir.path / "cuatro.png") == id);
    const auto t = textures::get(id);
    REQUIRE(t);
    // En el centro de cada píxel el color es exacto.
    CHECK(t->sample({0.25f, 0.75f}).isApprox(Vec3(1, 0, 0), 1e-3f));
    CHECK(t->sample({0.75f, 0.75f}).isApprox(Vec3(0, 1, 0), 1e-3f));
    CHECK(t->sample({0.25f, 0.25f}).isApprox(Vec3(0, 0, 1), 1e-3f));
    CHECK(t->sample({-0.75f, 3.25f}).isApprox(Vec3(0, 0, 1), 1e-3f));
    CHECK(t->sample({1e30f, std::nanf("")}).allFinite());
    CHECK(textures::get(0) == nullptr);
    CHECK(textures::get(987654) == nullptr);
}

TEST_CASE("textura: un archivo que cambia se vuelve a leer", "[textures]") {
    TempDir dir;
    const int32_t before = textures::add(fourColors(dir));
    savePng(Image{1, 1, {0, 0, 0, 255}}, dir.path / "cuatro.png");
    const int32_t after = textures::add(dir.path / "cuatro.png");
    CHECK(after != before);
    CHECK(textures::get(after)->sample({0.5f, 0.5f}).norm() < 1e-3f);
}

TEST_CASE("uv: sin proyección, la imagen ocupa un metro en cada cara", "[textures]") {
    const Geometry g = unitCube();
    // La cara de delante se lee de izquierda a derecha y de abajo arriba.
    const Vec2 a = uvAt(g, Vec3(-0.25f, -0.25f, 0.5f)), b = uvAt(g, Vec3(0.25f, -0.25f, 0.5f)), c = uvAt(g, Vec3(-0.25f, 0.25f, 0.5f));
    CHECK(close(b - a, Vec2(0.5f, 0)));
    CHECK(close(c - a, Vec2(0, 0.5f)));
    // La de atrás también, vista desde atrás.
    CHECK(close(uvAt(g, Vec3(-0.25f, 0, -0.5f)) - uvAt(g, Vec3(0.25f, 0, -0.5f)), Vec2(0.5f, 0)));
    CHECK(close(uvAt(g, Vec3(0.5f, 0, -0.25f)) - uvAt(g, Vec3(0.5f, 0, 0.25f)), Vec2(0.5f, 0)));
}

TEST_CASE("uv: ajustada al objeto, cada cara de la caja enseña la imagen entera", "[textures]") {
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(2, 4, 6)}, {"center", Vec3(5, 5, 5)}});
    const Geometry g = b.geometry(b.add("uv", {{"mode", std::string("box")}, {"fit", true}}, {box}));
    // Un poco hacia dentro: la esquina exacta es de tres caras.
    CHECK(close(uvAt(g, Vec3(4.02f, 3.04f, 8)), Vec2(0.01f, 0.01f)));
    CHECK(close(uvAt(g, Vec3(5.98f, 6.96f, 8)), Vec2(0.99f, 0.99f)));
    CHECK(close(uvAt(g, Vec3(6, 6.96f, 2.06f)), Vec2(0.99f, 0.99f)));
}

TEST_CASE("uv: tamaño, giro y desplazamiento", "[textures]") {
    Bench b;
    const NodeId grid = b.add("grid", {{"size_x", 4.0}, {"size_z", 4.0}});
    const auto at = [&](std::vector<std::pair<std::string, ParamValue>> params, Vec3 p) {
        params.push_back({"mode", std::string("plane")});
        params.push_back({"axis", std::string("y")});
        return uvAt(b.geometry(b.add("uv", params, {grid})), p);
    };
    CHECK(close(at({{"width", 2.0}, {"height", 0.5}}, Vec3(1, 0, -1)) - at({{"width", 2.0}, {"height", 0.5}}, Vec3(0, 0, 0)), Vec2(0.5f, 2)));
    CHECK(close(at({{"move", Vec3(0.25f, 0.5f, 0)}}, Vec3(1, 0, 0)) - at({}, Vec3(1, 0, 0)), Vec2(0.25f, 0.5f)));
    // Un cuarto de vuelta: lo que iba hacia la derecha va hacia arriba.
    CHECK(close(at({{"turn", 90.0}}, Vec3(1, 0, 0)) - at({{"turn", 90.0}}, Vec3(0, 0, 0)), Vec2(0, 1)));
}

TEST_CASE("uv: el cilindro y la esfera dan la vuelta completa", "[textures]") {
    Bench b;
    const NodeId tube = b.add("cylinder", {{"radius", 1.0}, {"top_radius", 1.0}, {"height", 2.0}});
    const Geometry g = b.geometry(b.add("uv", {{"mode", std::string("cylinder")}, {"fit", true}, {"repeat", 3}}, {tube}));
    const TextureMap map(g);
    const Vec2 low = map.at(0, Vec3(1, -1, 0)), high = map.at(0, Vec3(1, 1, 0)), quarter = map.at(0, Vec3(0, -1, -1));
    CHECK(std::abs(high.y() - low.y() - 1) < 1e-4f);
    CHECK(std::abs(quarter.x() - low.x() - 0.75f) < 1e-4f);
    const Geometry ball = b.geometry(b.add("uv", {{"mode", std::string("sphere")}, {"fit", true}}, {b.add("sphere")}));
    CHECK(std::abs(TextureMap(ball).at(0, Vec3(0, 1, 0)).y() - 1) < 1e-3f);
    CHECK(std::abs(TextureMap(ball).at(0, Vec3(1, 0, 0)).y() - 0.5f) < 1e-3f);
    // Las esquinas de una cara que cruza la costura no dan un salto.
    const std::vector<Vec2> corners = cornerUvs(ball);
    for (size_t f = 0; f < ball.primCount(); ++f)
        for (auto k = ball.primStarts()[f] + 1; k < ball.primStarts()[f + 1]; ++k)
            CHECK(std::abs(corners[size_t(k)].x() - corners[size_t(k - 1)].x()) < 0.5f);
}

TEST_CASE("uv: la imagen no se mueve al deformar, cortar ni unir", "[textures]") {
    Bench b;
    const NodeId box = b.add("box", {{"size", Vec3(2, 2, 2)}});
    const NodeId uv = b.add("uv", {{"mode", std::string("box")}, {"width", 1.3}, {"turn", 30.0}}, {box});
    const Vec3 where(0.31f, 0.42f, 1);
    const Vec2 expected = uvAt(b.geometry(uv), where);
    const Geometry moved = b.geometry(b.add("transform", {{"translate", Vec3(3, 0, 0)}}, {uv}));
    CHECK(close(uvAt(moved, where + Vec3(3, 0, 0)), expected));
    const Geometry broken = b.geometry(b.add("voronoi_fracture", {{"pieces", 12}}, {uv}));
    CHECK(close(uvAt(broken, where), expected, 1e-3f));
    // Unida a otra cosa que no tiene textura, cada una conserva lo suyo.
    const NodeId other = b.add("transform", {{"translate", Vec3(9, 0, 0)}}, {b.add("box")});
    const Geometry both = b.geometry(b.add("merge", {}, {other, uv}));
    CHECK(close(uvAt(both, where), expected));
    CHECK(close(uvAt(both, Vec3(9.25f, 0, 0.5f)) - uvAt(both, Vec3(9, 0, 0.5f)), Vec2(0.25f, 0)));
}

TEST_CASE("uv: las de cada esquina se conservan, partiendo las caras que no encajan", "[textures]") {
    Geometry g = Geometry::fromPolygons({{0, 0, 0}, {2, 0, 0}, {2, 1, 0}, {0, 1, 0}, {3, 0, 0}, {3, 1, 0}}, {0, 4, 8}, {0, 1, 2, 3, 1, 4, 5, 2});
    const std::vector<Vec2> flat{{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0.5f, 0.5f}, {0.7f, 0.5f}, {0.7f, 0.9f}, {0.5f, 0.9f}};
    setCornerUvs(g, flat);
    CHECK(g.primCount() == 2);
    const auto back = cornerUvs(g);
    REQUIRE(back.size() == flat.size());
    for (size_t i = 0; i < flat.size(); ++i) CHECK(close(back[i], flat[i], 1e-3f));

    Geometry bent = Geometry::fromPolygons({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, {0, 4}, {0, 1, 2, 3});
    setCornerUvs(bent, std::vector<Vec2>{{0, 0}, {1, 0}, {0.5f, 0.5f}, {0, 1}});
    CHECK(bent.primCount() == 2);
    const auto uvs = cornerUvs(bent);
    for (size_t k = 0; k < uvs.size(); ++k)
        if (bent.vertices()[k] == 2) CHECK(close(uvs[k], Vec2(0.5f, 0.5f), 1e-3f));
    // Una cara sin superficie no estropea el resto.
    Geometry line = Geometry::fromPolygons({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}, {0, 3}, {0, 1, 2});
    setCornerUvs(line, std::vector<Vec2>{{0, 0}, {1, 0}, {1, 1}});
    for (const Vec2& t : cornerUvs(line)) CHECK(t.allFinite());
}

TEST_CASE("material: una imagen da el color, la rugosidad y el relieve", "[textures]") {
    TempDir dir;
    const std::string file = toUtf8(fourColors(dir));
    Bench b;
    const NodeId box = b.add("box");
    const NodeId m = b.add("material", {{"texture", file}, {"rough_texture", file}, {"bump_texture", file}, {"bump", 0.02}}, {box});
    const Material look = Materials(b.geometry(m)).prim(0);
    CHECK(look.texture > 0);
    CHECK(look.texture == look.roughTexture);
    CHECK(look.bump == 0.02f);
    CHECK(look.color == Vec3(1, 1, 1));  // la imagen se ve con sus colores
    b.graph.setParam(m, "tint", true);
    CHECK(Materials(b.geometry(m)).prim(0).color.x() < 0.9f);
    // El material se pone aquí: desde aquí la imagen acompaña a la superficie.
    const Geometry moved = b.geometry(b.add("transform", {{"translate", Vec3(0.4f, 0, 0)}}, {m}));
    CHECK(close(uvAt(moved, Vec3(0.4f, 0, 0.5f)), uvAt(b.geometry(m), Vec3(0, 0, 0.5f))));

    b.graph.setParam(m, "texture", toUtf8(dir.path / "nada.png"));
    CHECK_THAT(b.error(m), ContainsSubstring("nada.png"));
}

TEST_CASE("material: al cambiar el archivo de la imagen se vuelve a calcular", "[textures]") {
    TempDir dir;
    Bench b;
    const NodeId m = b.add("material", {{"texture", toUtf8(fourColors(dir))}}, {b.add("box")});
    const int32_t before = Materials(b.geometry(m)).prim(0).texture;
    savePng(Image{3, 1, std::vector<uint8_t>(12, 9)}, dir.path / "cuatro.png");
    const int32_t after = Materials(b.geometry(m)).prim(0).texture;
    CHECK(after != before);
    CHECK(textures::get(after)->width() == 3);
}

TEST_CASE("uv: combinar y remallar conservan la imagen de un objeto que se movió", "[textures]") {
    Bench b;
    const NodeId uv = b.add("uv", {{"width", 10.0}, {"height", 10.0}}, {b.add("box", {{"size", Vec3(10, 10, 10)}})});
    const NodeId small = b.add("transform", {{"scale", Vec3(0.2f, 0.2f, 0.2f)}, {"translate", Vec3(4, 0, 0)}}, {uv});
    const Vec3 where(4.3f, 0.4f, 1);
    const Vec2 expected = uvAt(b.geometry(small), where);
    const NodeId hole = b.add("box", {{"size", Vec3(0.5f, 0.5f, 5)}, {"center", Vec3(3.5f, -0.5f, 0)}});
    for (const char* op : {"subtract", "union"}) CHECK(close(uvAt(b.geometry(b.add("boolean", {{"operation", op}}, {small, hole})), where), expected, 1e-3f));
    CHECK(close(uvAt(b.geometry(b.add("remesh", {{"resolution", 40}}, {small})), where), expected, 2e-2f));
}

TEST_CASE("Escena: se puede mirar por una cámara conectada", "[look]") {
    Bench b;
    const NodeId other = b.add("scene", {{"use_camera", true}, {"camera", Vec3(1, 2, 3)}, {"target", Vec3(0, 1, 0)}, {"fov", 25.0}, {"roll", 12.0}, {"sun", 9.0}}, {b.add("box")});
    const NodeId scene = b.add("scene", {{"camera", Vec3(9, 9, 9)}, {"sun", 2.0}}, {b.add("sphere"), other});
    const SceneSettings s = SceneSettings::of(b.geometry(scene));
    CHECK((s.hasCamera && s.camera == Vec3(1, 2, 3) && s.target == Vec3(0, 1, 0)));
    CHECK((s.fov == 25 && s.roll == 12));
    CHECK(s.sun == 2);  // de la otra solo se toma la cámara
    b.graph.setParam(other, "use_camera", false);
    CHECK(b.error(scene).find("no trae ninguna") != std::string::npos);
}
