// Traer un personaje o una toma, y ponerles efectos con una frase.
#include "ff/assistant.h"
#include "ff/create.h"
#include "ff/files.h"
#include "ff/look.h"
#include "ff/mesh_io.h"
#include "ff/picture.h"
#include "ff/sequence.h"
#include "cook_helpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;

namespace {

/// Un muñeco cerrado y de pie, guardado en centímetros y lejos del origen.
std::filesystem::path doll(const TempDir& dir) {
    Bench b;
    const NodeId ball = b.add("sphere", {{"radius", 40.0}, {"center", Vec3(300, 100, 0)}, {"segments", 24}, {"rings", 16}});
    const NodeId tall = b.add("transform", {{"scale", Vec3(0.5f, 2.2f, 0.5f)}}, {ball});
    saveMesh(b.geometry(tall), dir.path / "robot.glb");
    return "robot.glb";
}

Geometry at(const Graph& g, const std::filesystem::path& folder, int frame) {
    const auto r = Cooker().cook(g, g.displayNode(), folder, {}, frame);
    for (const auto& [id, report] : r.reports) {
        INFO(g.find(id)->name << ": " << report.message);
        CHECK(report.state != NodeReport::State::Error);
    }
    REQUIRE(r.geometry);
    return *r.geometry;
}

/// Una toma: alguien de rojo delante de un plató verde, que no es verde puro.
std::filesystem::path take(const TempDir& dir, const std::string& name, int frames, Vec3 screen = Vec3(0.24f, 0.66f, 0.3f)) {
    const auto linear = [](float v) { return std::pow(v, 2.2f); };
    SequenceWriter w(dir.path / name, 1, frames, 30);
    for (int f = 1; f <= frames; ++f) {
        Picture p(160, 90);
        for (int y = 0; y < 90; ++y)
            for (int x = 0; x < 160; ++x) {
                const bool person = std::abs(x - 70 - f * 2) < 15 && y > 20;
                const Vec3 c = person ? Vec3(0.8f, 0.2f, 0.15f) : Vec3(screen * (0.95f + 0.1f * float(x) / 160));
                p.at(x, y) = Vec4(linear(c.x()), linear(c.y()), linear(c.z()), 1);
            }
        Geometry g;
        g.picture = std::make_shared<const Picture>(std::move(p));
        w.add(g, f);
    }
    w.finish();
    return name;
}

}  // namespace

TEST_CASE("con una foto sale un objeto en la escena, y se le puede poner un efecto", "[effects]") {
    const auto folder = std::filesystem::temp_directory_path() / "ff-foto-3d";
    std::filesystem::create_directories(folder);
    Image photo;
    photo.width = photo.height = 64;
    photo.rgba.assign(size_t(64 * 64 * 4), 255);
    for (int y = 8; y < 56; ++y)
        for (int x = 24; x < 40; ++x)
            for (int k = 0; k < 3; ++k) photo.rgba[size_t(y * 64 + x) * 4 + size_t(k)] = 60;
    savePng(photo, folder / "bote.png");
    Graph g;
    create::Photos photos;
    CHECK_THROWS(create::photos(g, photos, folder));
    CHECK(g.nodes().empty());
    photos.front = folder / "bote.png";
    photos.height = 0.3;
    const NodeId made = create::photos(g, photos, folder);
    CHECK(g.find(made)->name == "bote");
    CHECK(create::subject(g, "que arda") == made);
    CHECK_FALSE(std::get<bool>(g.find(made)->params.at("hollow")));
    std::filesystem::copy_file(folder / "bote.png", folder / "Jarrón azul_2.png", std::filesystem::copy_options::overwrite_existing);
    Graph other;
    photos.front = folder / "Jarrón azul_2.png";
    CHECK(std::get<bool>(other.find(create::photos(other, photos, folder))->params.at("hollow")));
    Cooker cooker;
    const auto result = cooker.cook(g, made, folder, {}, 1);
    REQUIRE(result.geometry);
    CHECK(std::abs(result.geometry->bounds().max.y() - 0.3f) < 0.02f);
    CHECK_FALSE(create::effect(g, made, "de oro", folder).empty());
    std::filesystem::remove_all(folder);
}

TEST_CASE("un personaje que se trae llega de pie, en el suelo y a su tamaño", "[effects]") {
    TempDir dir;
    Graph g;
    const NodeId id = create::bring(g, doll(dir), dir.path);
    const Bounds b = at(g, dir.path, 1).bounds();
    CHECK(std::abs(b.min.y()) < 0.01f);
    CHECK(std::abs(b.max.y() - 1.75f) < 0.02f);
    CHECK(std::abs(b.center().x()) < 0.01f);
    CHECK(g.displayNode() == id);
    CHECK(g.nodes().size() == 2);
    // El proyecto se puede llevar a otra carpeta con sus archivos.
    REQUIRE(g.findByName("Archivo_de_robot"));
    CHECK(std::get<std::string>(g.findByName("Archivo_de_robot")->params.at("path")) == "robot.glb");
    CHECK(create::subject(g, "que arda el robot") == id);

    // Con otra cosa en la escena se unen, y la cámara sigue en su sitio.
    Graph other;
    create::add(other, "una mesa");
    const NodeId scene = other.addNode("scene");
    other.connect(other.displayNode(), scene, 0);
    other.setDisplayNode(scene);
    create::bring(other, "robot.glb", dir.path);
    CHECK(other.displayNode() == scene);
    CHECK(other.find(other.find(scene)->inputs[0])->type == "merge");
    CHECK(at(other, dir.path, 1).pointCount() > at(g, dir.path, 1).pointCount());

    const std::string before = assistant::describe(g);
    CHECK_THROWS_WITH(create::bring(g, "nada.glb", dir.path), ContainsSubstring("nada.glb"));
    dir.write("mal.glb", "roto");
    CHECK_THROWS_WITH(create::bring(g, "mal.glb", dir.path), ContainsSubstring("mal.glb"));
    dir.write("a.doc", "x");
    CHECK_THROWS_WITH(create::bring(g, "a.doc", dir.path), ContainsSubstring("doc"));
    CHECK(assistant::describe(g) == before);
}

TEST_CASE("cada efecto se calcula sin fallos y cambia lo que se ve", "[effects]") {
    TempDir dir;
    Graph start;
    const NodeId who = create::bring(start, doll(dir), dir.path);
    const Geometry plain = at(start, dir.path, 6);
    for (const std::string& name : create::effects()) {
        INFO(name);
        Graph g = start;
        REQUIRE_FALSE(create::effect(g, who, name, dir.path, 2).empty());
        // Para la prueba basta con poco detalle.
        std::vector<NodeId> clouds;
        for (const auto& [id, n] : g.nodes())
            if (n.type == "smoke") clouds.push_back(id);
        for (const NodeId id : clouds) g.setParam(id, "resolution", 24);
        CHECK(g.displayNode() != who);
        const Geometry now = at(g, dir.path, 6);
        CHECK((now.pointCount() != plain.pointCount() || !now.volumes.empty() || Materials(now).prim(0).color != Materials(plain).prim(0).color));
        CHECK(now.bounds().valid());
    }
}

TEST_CASE("al desintegrarse queda ceniza y desaparece el cuerpo", "[effects]") {
    TempDir dir;
    Graph g;
    const NodeId who = create::bring(g, doll(dir), dir.path);
    const size_t faces = at(g, dir.path, 1).primCount();
    create::effect(g, who, "que se desintegre", dir.path, 10);
    CHECK(at(g, dir.path, 5).primCount() == faces);
    CHECK(at(g, dir.path, 40).primCount() < faces * 3 / 4);
    CHECK(at(g, dir.path, 90).primCount() < faces / 20 + 1);
}

TEST_CASE("los efectos se ponen a quien se nombra y se suman", "[effects]") {
    TempDir dir;
    Graph g;
    create::bring(g, doll(dir), dir.path);
    create::add(g, "una silla");
    CHECK_FALSE(create::effect(g, create::subject(g, "que la silla sea de oro"), "que la silla sea de oro", dir.path).empty());
    const NodeId gold = g.findByName("Oro")->id;
    CHECK(g.find(g.find(gold)->inputs[0])->type == "furniture");
    create::effect(g, create::subject(g, "robot"), "que arda", dir.path);
    REQUIRE(g.findByName("Fuego"));
    CHECK(at(g, dir.path, 3).pointCount() > 0);

    const Graph before = g;
    CHECK(create::effect(g, gold, "que baile salsa", dir.path).empty());
    CHECK(g == before);
    CHECK(create::subject(Graph(), "que arda") == kNoNode);
    Graph two;
    create::add(two, "una taza roja y una taza azul");
    CHECK(two.find(create::subject(two, "que la taza azul eche humo"))->name == "taza_azul");
}

TEST_CASE("lo primero que se crea no sale dos veces", "[effects]") {
    Graph g;
    create::add(g, "una taza roja");
    CHECK(g.nodes().size() == 1);
    create::add(g, "una silla");
    REQUIRE(g.find(g.displayNode())->type == "merge");
    CHECK(g.find(g.displayNode())->inputs.size() == 2);
}

TEST_CASE("una toma con croma se recorta sola y va sobre el fondo", "[effects]") {
    TempDir dir;
    // El fondo puede tener otra forma: llena el cuadro.
    Picture sky(50, 50);
    for (auto& c : sky.color) c = Vec4(0.05f, 0.1f, 0.6f, 1);
    savePicture(sky, dir.path / "cielo.png");
    for (const Vec3& screen : {Vec3(0.24f, 0.66f, 0.3f), Vec3(0.15f, 0.3f, 0.75f)}) {
        Graph g;
        create::chroma(g, take(dir, "toma.avi", 4, screen), "cielo.png", dir.path);
        CHECK(g.timeline().last == 4);
        CHECK(g.timeline().fps == 30);
        for (const int frame : {1, 4}) {
            const Geometry made = at(g, dir.path, frame);
            REQUIRE(made.picture);
            const Picture& p = *made.picture;
            CHECK(p.width == 160);
            CHECK(p.height == 90);
            const Vec4 back = p.at(8, 40), person = p.at(70 + frame * 2, 60);
            CHECK(back.z() > 0.5f);
            CHECK(back.y() < 0.16f);
            CHECK(person.x() > 0.2f);
            CHECK(person.z() < 0.5f * person.x());
        }
    }
}

TEST_CASE("la toma se oscurece para ir de noche", "[effects]") {
    TempDir dir;
    const auto shade = [&](float light) {
        Picture back(40, 30);
        for (auto& c : back.color) c = Vec4(light, light, light * 1.3f, 1);
        savePicture(back, dir.path / "fondo.png");
        Graph g;
        create::chroma(g, take(dir, "toma.avi", 1), "fondo.png", dir.path);
        return at(g, dir.path, 1).picture->at(72, 60).x();
    };
    const float night = shade(0.01f), day = shade(0.5f);
    CHECK(night < 0.6f * day);
    CHECK(night > 0.05f);
}

TEST_CASE("la IA puede montar cualquier red, pero no ejecutar código", "[effects]") {
    Graph g;
    assistant::apply(g, R"([{"accion":"nodo","texto":"box","nombre":"Bloque"},{"accion":"nodo","texto":"deform","nombre":"Torcido","nodo":"Bloque"},
        {"accion":"poner","nodo":"Torcido","dato":"type","valor":"twist"},{"accion":"nodo","texto":"sphere","nombre":"Bola grande"},{"accion":"nodo","texto":"merge","nombre":"Todo"},
        {"accion":"unir","texto":"Torcido","nodo":"Todo","valor":0},{"accion":"unir","texto":"bola grande","nodo":"Todo","valor":1},{"accion":"ver","nodo":"Todo"}])");
    CHECK(g.find(g.displayNode())->name == "Todo");
    CHECK(g.find(g.displayNode())->inputs.size() >= 2);
    CHECK(Cooker().cook(g, g.displayNode()).geometry);
    // Uno en medio no corta la cadena.
    assistant::apply(g, R"([{"accion":"nodo","texto":"material","nombre":"Rojo","nodo":"Torcido"}])");
    CHECK(g.find(g.findByName("Todo")->inputs[0])->name == "Rojo");

    const Graph before = g;
    for (const char* bad : {R"([{"accion":"nodo","texto":"python","nombre":"x"}])", R"([{"accion":"nodo","texto":"no_hay"}])", R"([{"accion":"unir","texto":"Todo","nodo":"Bola","valor":0}])",
                            R"([{"accion":"unir","texto":"Todo","nodo":"Torcido","valor":0}])", R"([{"accion":"unir","texto":"Bola","nodo":"Todo","valor":-1}])", R"([{"accion":"nodo","texto":"box","nodo":"Bola"}])",
                            R"([{"accion":"nodo","texto":"export_obj","nombre":"E","nodo":"Todo"},{"accion":"poner","nodo":"E","dato":"path","valor":"/tmp/x.obj"}])"}) {
        INFO(bad);
        CHECK_THROWS(assistant::apply(g, bad));
        CHECK(g == before);
    }
    CHECK_THAT(assistant::nodeGuide("croma fondo verde"), ContainsSubstring("image_key"));
    CHECK_THAT(assistant::nodeGuide("humo"), ContainsSubstring("resolution"));
    CHECK(assistant::nodeGuide({}, true).find("python") == std::string::npos);
}
