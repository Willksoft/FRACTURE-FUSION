#include "ff/foley.h"
#include "ff/create.h"
#include "cook_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace ff;

namespace {

double loudness(const Sound& s, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; ++i) sum += double(s.samples[i]) * s.samples[i];
    return std::sqrt(sum / double(std::max<size_t>(1, to - from)));
}

/// Veces por segundo que la onda cruza el cero: más alta, más aguda.
double crossings(const Sound& s) {
    int n = 0;
    for (size_t i = 2; i < s.samples.size(); i += 2) n += (s.samples[i] > 0) != (s.samples[i - 2] > 0);
    return n / s.seconds();
}

}  // namespace

TEST_CASE("cada sonido suena, no satura y sale igual siempre", "[foley]") {
    for (const auto& kind : foley::kinds()) {
        INFO(kind.id);
        foley::Effect e{.kind = std::string(kind.id)};
        e.seconds = std::min(3.0, kind.seconds);
        const Sound a = foley::make(e);
        CHECK(a.rate == 48000);
        CHECK(a.channels == 2);
        CHECK(std::abs(a.seconds() - e.seconds) < 0.001);
        float peak = 0;
        bool finite = true;
        for (const float v : a.samples) finite &= std::isfinite(v), peak = std::max(peak, std::abs(v));
        CHECK(finite);
        CHECK(peak <= 1);
        CHECK(peak > 0.05f);
        CHECK(foley::make(e).samples == a.samples);
    }
    CHECK_THROWS(foley::make({.kind = "nada"}));
}

TEST_CASE("intensidad, tamaño, distancia y variación se oyen", "[foley]") {
    const foley::Effect base{.kind = "golpe", .material = "metal"};
    foley::Effect big = base, tiny = base, far = base, other = base;
    big.size = 1, tiny.size = 0, far.distance = 0.8, other.seed = 2;
    CHECK(crossings(foley::make(tiny)) > 2 * crossings(foley::make(big)));
    const Sound close = foley::make(base), away = foley::make(far);
    CHECK(loudness(away, 0, away.samples.size()) < 0.7 * loudness(close, 0, close.samples.size()));
    CHECK(foley::make(other).samples != close.samples);
}

TEST_CASE("los ambientes se repiten sin que se note el corte", "[foley]") {
    for (const char* kind : {"lluvia", "viento", "habitacion", "fuego"}) {
        INFO(kind);
        const Sound s = foley::make({.kind = kind, .seconds = 6});
        // El salto del final al principio no es mayor que los de dentro.
        float inside = 0;
        for (size_t i = 2; i < s.samples.size(); i += 2) inside = std::max(inside, std::abs(s.samples[i] - s.samples[i - 2]));
        CHECK(std::abs(s.samples[0] - s.samples[s.samples.size() - 2]) <= inside);
        const size_t part = s.samples.size() / 8;
        CHECK(loudness(s, 0, part) > 0.2 * loudness(s, part, s.samples.size()));
    }
}

TEST_CASE("los sonidos se piden con palabras", "[foley]") {
    const auto boom = foley::describe("una explosión enorme a lo lejos");
    REQUIRE(boom);
    CHECK(boom->kind == "explosion");
    CHECK(boom->size > 0.9);
    CHECK(boom->distance > 0.5);
    CHECK(foley::describe("pasos en madera")->kind == "pasos");
    CHECK(foley::describe("Pasos en la grava")->material == "grava");
    CHECK(foley::describe("música triste de piano")->kind == "musica-triste");
    CHECK(foley::describe("trueno 3 segundos")->seconds == 3);
    CHECK_FALSE(foley::describe("xilofón cuántico"));
    CHECK(create::sound("puerta.wav")->type == "sound");
    CHECK(create::sound("alegre", true)->params.at("kind") == ParamValue(std::string("musica-alegre")));
    for (const auto& kind : foley::kinds())
        if (!kind.id.starts_with("musica")) CHECK(foley::describe(kind.label));
}
