#include "cook_helpers.h"

#include "ff/look.h"
#include "ff/mesh_ops.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

CookResult parts(const std::string& text) {
    Bench b;
    return b.cooker.cook(b.graph, b.add("object", {{"parts", text}}), {}, {}, 1);
}
Geometry made(const std::string& text) {
    const auto r = parts(text);
    if (!r.geometry) throw std::runtime_error(r.reports.begin()->second.message);
    return *r.geometry;
}
std::string complaint(const std::string& text) { return parts(text).reports.begin()->second.message; }

}  // namespace

TEST_CASE("objeto por piezas: cada forma encierra su volumen y mira hacia fuera", "[object]") {
    CHECK(signedVolume(made("caja 1 0 2 1 2 3 redondo 0")) == Approx(6).epsilon(1e-3));
    CHECK(signedVolume(made("cilindro 0 0 0 0,5 2 redondo 0")) == Approx(kPi / 2).epsilon(0.01));
    CHECK(signedVolume(made("cono 0 0 0 0,5 2 redondo 0")) == Approx(kPi / 6).epsilon(0.01));
    CHECK(signedVolume(made("esfera 0 0 0 1")) == Approx(4 * kPi / 3).epsilon(0.02));
    CHECK(signedVolume(made("tubo 0,1 0 0 0 0 1 0")) == Approx(kPi / 100).epsilon(0.05));
    CHECK(signedVolume(made("cojin 0 0 0 1 0,3 1 tela roja")) > 0.15);
    for (const char* shape : {"caja 0 0 0 1 1 1", "cilindro 0 0 0 0,5 2 0,2", "esfera 0 0 0 1 2 3", "tubo 0,02 0 0 0 0 1 0 1 1 0", "torno 0 0 0 0,1 0 0,2 0,5 0,05 1"}) {
        INFO(shape);
        CHECK(isClosed(made(shape)));
    }
}

TEST_CASE("objeto por piezas: la base, los giros, las repeticiones y el espejo caen en su sitio", "[object]") {
    const Bounds base = made("caja 1 0,5 2 1 2 3").bounds();
    CHECK(base.min.isApprox(Vec3(0.5f, 0.5f, 0.5f), 1e-3f));
    CHECK(base.max.isApprox(Vec3(1.5f, 2.5f, 3.5f), 1e-3f));
    const Bounds turned = made("caja 0 0 0 1 1 3 gira 90").bounds();
    CHECK(turned.max.x() == Approx(1.5).margin(1e-3));
    const Bounds row = made("caja 0 0 0 0,1 1 0,1 repite 4 0,5 0 0").bounds();
    CHECK(row.max.x() == Approx(1.55).margin(1e-3));
    const Geometry pair = made("cilindro 1 0 0 0,1 1 ladea 10 espejo");
    CHECK(pair.bounds().min.x() == Approx(-pair.bounds().max.x()).margin(1e-4));
    CHECK(signedVolume(pair) == Approx(2 * signedVolume(made("cilindro 1 0 0 0,1 1 ladea 10"))).epsilon(1e-3));
}

TEST_CASE("objeto por piezas: entiende materiales y colores sin mirar tildes ni mayúsculas", "[object]") {
    const Material gold = Materials(made("Esfera 0 0 0 1 LATÓN")).prim(0);
    CHECK(gold.metal == 1);
    const Material red = Materials(made("esfera 0 0 0 1 cerámica de color rojo brilla 2")).prim(0);
    CHECK(red.color.x() > 3 * red.color.y());
    CHECK(red.emission == Approx(2));
    CHECK(Materials(made("esfera 0 0 0 1 plastico #0080ff")).prim(0).color.isApprox(Vec3(0, 128 / 255.f, 1)));
    CHECK(Materials(made("esfera 0 0 0 1 vidrio")).prim(0).glass == 1);
    CHECK(Materials(made("caja 0 0 0 1 1 1 madera")).prim(0).texture != 0);
}

TEST_CASE("objeto por piezas: los errores dicen el renglón y qué falta", "[object]") {
    CHECK_THAT(complaint("# nada\ncaja 0 0 0 1 1"), ContainsSubstring("Renglón 2") && ContainsSubstring("seis números"));
    CHECK_THAT(complaint("piramide 0 0 0 1"), ContainsSubstring("«piramide»"));
    CHECK_THAT(complaint("caja 0 0 0 1 1 1 kriptonita"), ContainsSubstring("«kriptonita»"));
    CHECK_THAT(complaint("caja 0 0 0 1 -1 1"), ContainsSubstring("mayores que 0"));
    CHECK_THAT(complaint("esfera 0 0 0 1 repite 2 1"), ContainsSubstring("va un número"));
    CHECK(parts("").geometry->pointCount() == 0);
}
