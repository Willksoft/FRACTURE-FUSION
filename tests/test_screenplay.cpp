#include "ff/screenplay.h"
#include "ff/sound.h"
#include "cook_helpers.h"
#include "people/acting.h"
#include "screenplay/way.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <iterator>
#include <numeric>
#include <sstream>

using namespace ff;
using screenplay::LineType;

namespace {

int countType(const Graph& g, const std::string& type) {
    return int(std::count_if(g.nodes().begin(), g.nodes().end(), [&](const auto& n) { return n.second.type == type; }));
}
std::string actingOf(const Graph& g, const std::string& name) {
    const Node* n = g.findByName(name);
    return n ? std::get<std::string>(n->params.at("acting")) : "";
}
screenplay::Options steady() {
    screenplay::Options o;
    o.speech = [](const std::string& text, const std::string&, double) { return double(text.size()) * 0.06; };
    return o;
}

}  // namespace

TEST_CASE("el guion se lee por partes", "[screenplay]") {
    const auto s = screenplay::read("TÍTULO: Prueba\n\nPERSONAJES\nAna: mujer de 30 años, jersey rojo\nJOSÉ LUIS: hombre mayor\n\n"
                                    "1. INT. COCINA DE ANA - NOCHE\n\nAna está sentada. José Luis entra.\n\nANA (triste)\n¿Eres tú?\n(alegre)\n¡Qué alegría!\n\nJOSÉ LUIS: (serio) Sí, soy yo.\n\n"
                                    "PRIMER PLANO DE ANA\n\nMÚSICA: triste\n\nFUNDIDO A NEGRO.\n\nEXT. PARQUE. DÍA\nLos dos pasean.\n");
    CHECK(s.title == "Prueba");
    REQUIRE(s.cast.size() == 2);
    CHECK(s.cast[0].age == 30);
    REQUIRE(s.scenes.size() == 2);
    CHECK(s.scenes[0].inside);
    CHECK(s.scenes[0].place == "COCINA DE ANA");
    CHECK(s.scenes[0].time == "NOCHE");
    CHECK_FALSE(s.scenes[1].inside);
    CHECK(s.scenes[1].place == "PARQUE");
    CHECK(s.scenes[1].time == "DÍA");
    const auto& l = s.scenes[0].lines;
    REQUIRE(l.size() == 7);
    CHECK(l[0].type == LineType::Action);
    CHECK(l[1].who == "Ana");
    CHECK(l[1].how == "triste");
    CHECK(l[1].text == "¿Eres tú?");
    CHECK(l[2].how == "alegre");
    CHECK(l[2].text == "¡Qué alegría!");
    CHECK(l[3].who == s.cast[1].name);
    CHECK(l[3].text == "Sí, soy yo.");
    CHECK(l[4].type == LineType::Shot);
    CHECK(l[5].type == LineType::Music);
    CHECK(l[6].type == LineType::Transition);
}

TEST_CASE("un texto sin formato también vale", "[screenplay]") {
    const auto s = screenplay::read("Ana: Hola, Luis.\nLuis: Hola.\n");
    // Sin escena se entiende como lista de personajes; con una acción antes, como diálogo.
    CHECK(s.cast.size() == 2);
    const auto t = screenplay::read("Ana mira por la ventana.\nANA: Va a llover.\n");
    REQUIRE(t.scenes.size() == 1);
    CHECK(t.scenes[0].lines.size() == 2);
    CHECK(t.cast.size() == 1);
    CHECK(t.notes.size() == 2);
    CHECK_THROWS(screenplay::direct(screenplay::read("")));
}

TEST_CASE("el guion de muestra se convierte en película", "[screenplay]") {
    const auto film = screenplay::direct(screenplay::read(screenplay::sample()), steady());
    const Graph& g = film.graph;
    CHECK(film.notes.empty());
    CHECK(countType(g, "human") == 2);
    CHECK(countType(g, "voice") == 4);
    CHECK(countType(g, "film") == 1);
    CHECK(film.shots.size() >= 6);
    CHECK(film.shots.size() == size_t(countType(g, "scene")));
    CHECK(film.seconds > 15);
    CHECK(film.seconds < 60);
    CHECK(std::abs(double(g.timeline().last) / g.timeline().fps - film.seconds) < 0.1);
    // El primer plano pedido está, y ningún plano dura un suspiro.
    CHECK(std::any_of(film.shots.begin(), film.shots.end(), [](const auto& s) { return s.name == "Primer plano de Luis"; }));
    for (const auto& s : film.shots) CHECK(s.seconds > 0.95);
    CHECK(actingOf(g, "Ana").starts_with("0 sentado"));
    CHECK(actingOf(g, "Ana").find("de pie") != std::string::npos);
    CHECK(actingOf(g, "Ana").find("sorprendido") != std::string::npos);
    CHECK(actingOf(g, "Luis").find("anda ") != std::string::npos);
    // Todo llega a la película y se puede calcular de principio a fin.
    CHECK(g.upstream(g.displayNode()).size() == g.nodes().size());
    Cooker cooker;
    for (const int frame : {1, g.timeline().last / 2, g.timeline().last}) {
        const auto result = cooker.cook(g, g.displayNode(), {}, {}, frame);
        REQUIRE(result.geometry);
        CHECK(result.geometry->pointCount() > 1000);
        for (const auto& [id, report] : result.reports) {
            INFO(g.find(id)->name << ": " << report.message);
            CHECK(report.state != NodeReport::State::Error);
        }
    }
}

TEST_CASE("las voces no se pisan y las cámaras no cruzan el eje", "[screenplay]") {
    const auto script = screenplay::read("INT. SALÓN - DÍA\n\nAna y Luis se miran.\n\nANA: Uno dos tres cuatro cinco.\nLUIS: Seis siete ocho nueve.\nANA: Diez once doce.\nLUIS: Trece catorce quince.\nANA: Dieciséis.\nLUIS: Diecisiete dieciocho.\n");
    const auto film = screenplay::direct(script, steady());
    std::vector<std::pair<double, double>> said;
    for (const auto& [id, n] : film.graph.nodes())
        if (n.type == "voice") {
            const double start = std::get<double>(n.params.at("start"));
            said.emplace_back(start, start + double(std::get<std::string>(n.params.at("text")).size()) * 0.06);
        }
    std::sort(said.begin(), said.end());
    REQUIRE(said.size() == 6);
    for (size_t i = 1; i < said.size(); ++i) CHECK(said[i].first >= said[i - 1].second);
    const Vec3 a = std::get<Vec3>(film.graph.findByName("Ana")->params.at("position")), b = std::get<Vec3>(film.graph.findByName("Luis")->params.at("position"));
    const Vec3 way = b - a;
    int left = 0, right = 0;
    for (const auto& s : film.shots) {
        const Vec3 q = s.camera - a;
        (way.z() * q.x() - way.x() * q.z() > 0 ? left : right)++;
        CHECK(s.fov > 5);
        CHECK((s.camera - s.target).norm() > 0.4f);
    }
    CHECK((left == 0 || right == 0));
}

TEST_CASE("cada lugar tiene decorado", "[screenplay]") {
    for (const char* heading : {"INT. SALÓN - DÍA", "INT. COCINA - NOCHE", "INT. DORMITORIO - NOCHE", "INT. OFICINA - DÍA", "INT. BAR - NOCHE", "INT. SÓTANO - NOCHE", "EXT. CALLE - NOCHE", "EXT. PARQUE - DÍA", "EXT. PLAYA - ATARDECER", "EXT. DESIERTO - DÍA"}) {
        INFO(heading);
        const auto film = screenplay::direct(screenplay::read(std::string(heading) + "\n\nEva saluda.\n\nEVA: Hola.\n"), steady());
        const auto result = Cooker().cook(film.graph, film.graph.displayNode(), {}, {}, 20);
        REQUIRE(result.geometry);
        CHECK(result.geometry->pointCount() > 2000);
        for (const auto& [id, report] : result.reports) {
            INFO(film.graph.find(id)->name << ": " << report.message);
            CHECK(report.state != NodeReport::State::Error);
        }
        CHECK(film.notes.size() == 1);  // Solo que no se ha descrito a Eva.
    }
}

TEST_CASE("quien se acerca se queda al lado, no delante", "[screenplay]") {
    // La cámara mira desde +Z: si uno acaba delante del otro, le tapa.
    for (const char* place : {"SALÓN", "COCINA", "OFICINA", "BAR"}) {
        INFO(place);
        const auto film = screenplay::direct(screenplay::read(std::string("PERSONAJES\nAna: mujer\nLuis: hombre\n\nINT. ") + place + " - DÍA\n\nAna está sentada. Luis entra.\n\nAna se levanta y se acerca a Luis.\n\nANA\nHola.\n"), steady());
        const auto last = [&](const std::string& who) {
            const std::string acting = actingOf(film.graph, who);
            const size_t at = acting.rfind(" anda ");
            REQUIRE(at != std::string::npos);
            // El último punto del recorrido, delante de «en».
            std::istringstream words(acting.substr(at + 6, acting.find(" en ", at + 6) - at - 6));
            std::vector<float> all{std::istream_iterator<float>(words), {}};
            REQUIRE(all.size() >= 3);
            const float x = all[all.size() - 3], y = all[all.size() - 2], z = all.back();
            return Vec3(x, y, z);
        };
        const Vec3 gap = last("Ana") - last("Luis");
        CHECK(std::abs(gap.x()) > 0.7f);
        CHECK(std::abs(gap.z()) < 0.6f);
    }
}

TEST_CASE("nadie atraviesa los muebles, y se miran al hablar", "[screenplay]") {
    for (const char* place : {"SALÓN", "COCINA", "DORMITORIO", "OFICINA", "BAR"}) {
        const auto film = screenplay::direct(screenplay::read(std::string("PERSONAJES\nAna: mujer\nLuis: hombre\n\nINT. ") + place +
            " - DÍA\n\nAna está sentada. Luis entra.\n\nANA\nHola, papá, cuánto tiempo.\n\nAna se levanta y se acerca a Luis.\n\nLUIS\nHola, hija, qué alegría verte.\n\nLuis se acerca a la ventana.\n\nANA\nQuédate un poco más, por favor.\n"), steady());
        const auto stage = screenplay::placeFor(place, "DÍA", true);
        const auto floor = screenplay::Floor::of(stage, Registry::builtin());
        std::map<std::string, people::Path> paths;
        for (const char* who : {"Ana", "Luis"}) {
            const Node* n = film.graph.findByName(who);
            REQUIRE(n);
            const auto value = [&](const char* key) { return n->params.at(key); };
            paths.emplace(who, people::Path(people::readActing(std::get<std::string>(value("acting"))), std::get<Vec3>(value("position")), float(std::get<double>(value("turn")) * kPi / 180), people::Gait{}));
            INFO(place << ", " << who << "\n" << std::get<std::string>(value("acting")));
            float least = 1;
            double when = 0;
            for (double t = 0; t < film.seconds; t += 0.05) {
                const people::Stance s = paths.at(who).at(t);
                // Al sentarse y levantarse se está pegado al asiento, y de detrás de una mesa se sale de lado.
                const float r = floor->room(s.root), seat = std::accumulate(stage.seats.begin(), stage.seats.end(), 9.f, [&](float d, const auto& q) { return std::min(d, (s.root - q.at).norm()); });
                if (seat > 0.3f) CHECK(r > 0.02f);
                if (seat > 0.8f && r < least) least = r, when = t;
            }
            INFO("a " << least << " m de un mueble en " << when);
            CHECK(least > 0.16f);
        }
        float apart = 9;
        for (double t = 0; t < film.seconds; t += 0.05) apart = std::min(apart, (paths.at("Ana").at(t).root - paths.at("Luis").at(t).root).norm());
        INFO(place);
        CHECK(apart > 0.4f);
        // Quien habla tiene al otro delante, no a la espalda.
        for (const auto& [id, n] : film.graph.nodes()) {
            if (n.type != "voice") continue;
            const bool ana = n.name.find("Ana") != std::string::npos;
            const double t = std::get<double>(n.params.at("start")) + 1.2;
            const people::Stance me = paths.at(ana ? "Ana" : "Luis").at(t), you = paths.at(ana ? "Luis" : "Ana").at(t);
            if (me.sit > 0) continue;
            const Vec3 way = (you.root - me.root).normalized();
            INFO(place << ", " << n.name << " a los " << t);
            CHECK(way.dot(Vec3(std::sin(me.heading), 0, std::cos(me.heading))) > 0.6f);
        }
    }
}
