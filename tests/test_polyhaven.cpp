#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/library.h"
#include "ff/look.h"
#include "ff/texture.h"
#include "md5.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <set>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

void setVariable(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

/// Carpeta de datos propia mientras dura la prueba, para no depender de lo descargado.
struct Shelf : TempDir {
    std::string before;
    Shelf() {
        if (const char* old = std::getenv("FF_DATA")) before = old;
        setVariable("FF_DATA", toUtf8(path));
    }
    ~Shelf() { setVariable("FF_DATA", before); }
};

/// Carpeta en la que install() dejaría algo.
std::filesystem::path put(const Shelf& shelf, const char* folder, const std::string& id) {
    const auto place = shelf.path / "polyhaven" / folder / id;
    std::filesystem::create_directories(place);
    return place;
}

std::string png(int r, int g, int b) {
    return encodePng(Image{1, 1, {uint8_t(r), uint8_t(g), uint8_t(b), 255}});
}

}  // namespace

TEST_CASE("biblioteca de Poly Haven: el resumen MD5 es el de la norma") {
    CHECK(md5("") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(md5("abc") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(md5("12345678901234567890123456789012345678901234567890123456789012345678901234567890") == "57edf4a22be3c955ac49da2e2107b67a");
}

TEST_CASE("biblioteca de Poly Haven: la lista está completa y sin repetir") {
    std::set<std::pair<std::string, std::string>> seen;
    std::map<std::string, int> count;
    for (const auto& a : library::catalog()) {
        INFO(a.id);
        CHECK(seen.emplace(a.kind, a.id).second);
        ++count[a.kind];
        CHECK_FALSE(a.name.empty());
        CHECK_FALSE(a.words.empty());
        CHECK(a.bytes > 10'000);
        if (a.kind != "luz") CHECK(a.size.maxCoeff() > 0.01f);
    }
    CHECK(count.size() == 3);
    for (const auto& [kind, n] : count) CHECK(n >= 10);
}

TEST_CASE("biblioteca de Poly Haven: no se descarga nada que no sea de su sitio") {
    const Shelf shelf;
    CHECK_THROWS_WITH(library::install("casa", "x"), ContainsSubstring("luces, materiales y muebles"));
    for (const char* id : {"", "../fuera", "a/b", "a b", "https://otro.com/x"}) {
        CHECK_THROWS_WITH(library::install("mueble", id), ContainsSubstring("no es un identificador"));
        CHECK(library::installed("mueble", id).empty());
    }
    CHECK(std::filesystem::is_empty(shelf.path));
}

TEST_CASE("nodos de la biblioteca: sin descargar, avisan y la escena sigue") {
    const Shelf shelf;
    Bench b;
    const NodeId box = b.add("box");
    for (const char* type : {"library_light", "library_material"}) {
        const NodeId id = b.add(type, {}, {box});
        CHECK_THAT(b.warning(id), ContainsSubstring("ffusion-cli download"));
        CHECK(b.geometry(id).primCount() == 6);
        CHECK_FALSE(b.geometry(id).prims.has("texture"));
    }
    const NodeId sofa = b.add("library_model", {{"asset", std::string("sofa_02")}});
    CHECK_THAT(b.warning(sofa), ContainsSubstring("download mueble sofa_02"));
    CHECK(b.geometry(sofa).primCount() == 0);
    CHECK(std::filesystem::is_empty(shelf.path));  // un nodo nunca descarga por su cuenta
}

TEST_CASE("nodos de la biblioteca: usan lo descargado en cuanto llega") {
    const Shelf shelf;
    Bench b;
    const NodeId box = b.add("box");
    const NodeId wall = b.add("library_material", {{"asset", std::string("pared")}}, {box});
    const NodeId light = b.add("library_light", {{"asset", std::string("campo")}, {"turn", 30.0}, {"strength", 2.0}}, {box});
    const NodeId chair = b.add("library_model", {{"asset", std::string("silla")}, {"position", Vec3(5, 1, 0)}, {"size", 2.0}});
    CHECK_FALSE(b.warning(wall).empty());

    // Un material de medio metro, mitad de metal.
    const auto folder = put(shelf, "material", "pared");
    writeFileSafely(folder / "color.jpg", png(200, 10, 10));
    writeFileSafely(folder / "metal.jpg", png(128, 128, 128));
    CHECK(library::installed("material", "pared").empty());  // aún está a medias
    writeFileSafely(folder / "origen.json", R"({"size":[0.5,0.5]})");
    REQUIRE_FALSE(library::installed("material", "pared").empty());
    CHECK(b.warning(wall).empty());
    const Geometry g = b.geometry(wall);
    const Material m = Materials(g).prim(0);
    REQUIRE(m.texture > 0);
    CHECK(m.metal == Approx(0.5).margin(0.01));
    CHECK(textures::get(m.texture)->sample({0.5f, 0.5f}).x() > 0.5f);
    const auto uvs = cornerUvs(g);
    CHECK((uvs[0] - uvs[1]).norm() == Approx((g.positions()[size_t(g.vertices()[0])] - g.positions()[size_t(g.vertices()[1])]).norm() * 2));

    writeFileSafely(put(shelf, "luz", "campo") / "campo.hdr", png(90, 90, 90));
    writeFileSafely(put(shelf, "luz", "campo") / "origen.json", "{}");
    const SceneSettings s = SceneSettings::of(b.geometry(light));
    CHECK(s.environment > 0);
    CHECK(s.environmentTurn == 30);
    CHECK(s.sky == 2);
    CHECK(s.sun == 0);  // el sol ya está en la fotografía

    // Un triángulo de un metro, al doble de tamaño y apoyado donde se pide.
    CHECK(b.geometry(chair).primCount() == 0);
    writeFileSafely(put(shelf, "mueble", "silla") / "silla.gltf", R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
"bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}]})");
    writeFileSafely(put(shelf, "mueble", "silla") / "origen.json", "{}");
    const Bounds bounds = b.geometry(chair).bounds();
    CHECK((bounds.min - Vec3(4, 1, 0)).norm() < 1e-5f);
    CHECK((bounds.max - Vec3(6, 3, 0)).norm() < 1e-5f);
}
