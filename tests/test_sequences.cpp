// Animaciones guardadas: USD con el tiempo dentro, vídeo AVI y humo en VDB.
#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/look.h"
#include "ff/mesh_io.h"
#include "ff/picture.h"
#include "ff/sequence.h"
#include "ffmpeg.h"
#include "video.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstring>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

size_t countOf(const std::string& text, std::string_view word) {
    size_t n = 0;
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) ++n;
    return n;
}

Image flat(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    Image im{w, h, {}};
    for (int i = 0; i < w * h; ++i) im.rgba.insert(im.rgba.end(), {r, g, b, 255});
    return im;
}

size_t filesIn(const std::filesystem::path& folder) {
    return size_t(std::distance(std::filesystem::directory_iterator(folder), std::filesystem::directory_iterator()));
}

std::filesystem::path threeColors(const TempDir& dir) {
    SequenceWriter w(dir.path / "v.avi", 1, 3, 24);
    w.add(flat(32, 16, 255, 0, 0), 1);
    w.add(flat(32, 16, 0, 255, 0), 2);
    w.add(flat(32, 16, 0, 0, 255), 3);
    w.finish();
    return dir.path / "v.avi";
}

}  // namespace

TEST_CASE("USD animado: lo que no cambia se escribe una vez", "[sequences]") {
    TempDir dir;
    SequenceWriter w(dir.path / "a.usda", 1, 3, 30);
    CHECK(w.oneFile());
    for (int f = 1; f <= 3; ++f) w.add(unitCube(Vec3(float(f), 0, 0)), f);
    CHECK_FALSE(std::filesystem::exists(dir.path / "a.usda"));
    w.finish();
    CHECK(filesIn(dir.path) == 1);  // sin restos temporales
    const std::string text = readFile(dir.path / "a.usda");
    CHECK_THAT(text, ContainsSubstring("startTimeCode = 1") && ContainsSubstring("endTimeCode = 3") && ContainsSubstring("timeCodesPerSecond = 30"));
    CHECK_THAT(text, ContainsSubstring("point3f[] points.timeSamples = {\n            1: [(0.5, -0.5, -0.5)"));
    CHECK_THAT(text, ContainsSubstring("            3: [(2.5, -0.5, -0.5)"));
    CHECK_THAT(text, ContainsSubstring("int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]"));
    CHECK(countOf(text, "faceVertexIndices") == 1);
    CHECK(countOf(text, "timeSamples") == 2);  // puntos y caja
}

TEST_CASE("USD animado: tras una pausa no se adelanta al movimiento", "[sequences]") {
    TempDir dir;
    SequenceWriter w(dir.path / "a.usda", 1, 4, 24);
    for (int f = 1; f <= 4; ++f) w.add(unitCube(Vec3(f < 4 ? 0.f : 5.f, 0, 0)), f);
    w.finish();
    const std::string text = readFile(dir.path / "a.usda");
    const std::string points = text.substr(text.find("points.timeSamples"));
    CHECK_THAT(points, ContainsSubstring("1: [(-0.5") && ContainsSubstring("3: [(-0.5") && ContainsSubstring("4: [(4.5"));
}

TEST_CASE("USD animado: piezas que aparecen, y colores y materiales que cambian", "[sequences]") {
    TempDir dir;
    SequenceWriter w(dir.path / "a.usda", 1, 3, 24);
    for (int f = 1; f <= 3; ++f) {
        Geometry a = unitCube();
        a.prims.edit<int32_t>(attr::piece).assign(6, 0);
        setMaterial(a, {Vec3(float(f) / 3, 0, 0), 0.5f, 0, 0, 0}, "all");
        if (f == 2) {
            Geometry b = unitCube(Vec3(3, 0, 0));
            b.prims.edit<int32_t>(attr::piece).assign(6, 1);
            setMaterial(b, {Vec3(0, 1, 0), 0.5f, 0, 0, 0}, "all");
            a.append(b);
        }
        w.add(a, f);
    }
    w.finish();
    const std::string text = readFile(dir.path / "a.usda");
    CHECK(countOf(text, "def Material") == 2);  // el rojo cambia de tono sin crear otros
    CHECK(countOf(text, "color3f inputs:diffuseColor.timeSamples") == 1);
    CHECK_THAT(text.substr(text.find("def Mesh \"pieza_1\"")),
               ContainsSubstring("token visibility.timeSamples = {\n            1: \"invisible\",\n            2: \"inherited\",\n            3: \"invisible\""));
}

TEST_CASE("USD animado: una malla que cambia de caras lleva todas sus formas", "[sequences]") {
    TempDir dir;
    SequenceWriter w(dir.path / "a.usda", 1, 2, 24);
    w.add(unitCube(), 1);
    w.add(torus(4, 3), 2);
    w.finish();
    const std::string text = readFile(dir.path / "a.usda");
    for (const char* name : {"faceVertexCounts.timeSamples", "faceVertexIndices.timeSamples", "normals.timeSamples", "points.timeSamples"}) CHECK_THAT(text, ContainsSubstring(name));
}

TEST_CASE("secuencias: sin terminar no queda nada escrito", "[sequences]") {
    TempDir dir;
    {
        SequenceWriter usd(dir.path / "a.usda", 1, 5, 24), video(dir.path / "a.avi", 1, 5, 24);
        usd.add(unitCube(), 1);
        video.add(flat(8, 8, 1, 2, 3), 1);
    }
    CHECK(filesIn(dir.path) == 0);
    SequenceWriter empty(dir.path / "b.usda", 1, 2, 24);
    empty.add(Geometry(), 1);
    CHECK_THROWS_AS(empty.finish(), CookError);
}

TEST_CASE("secuencias: los demás formatos van numerados", "[sequences]") {
    TempDir dir;
    SequenceWriter w(dir.path / "a.obj", 1, 2, 24);
    CHECK_FALSE(w.oneFile());
    for (int f = 1; f <= 2; ++f) w.add(unitCube(), f);
    w.finish();
    CHECK(std::filesystem::exists(dir.path / "a_0002.obj"));
    SequenceWriter one(dir.path / "b.png", 7, 7, 24);
    one.add(flat(4, 4, 9, 9, 9), 7);
    CHECK(std::filesystem::exists(dir.path / "b.png"));
}

TEST_CASE("vídeo: lo guardado se vuelve a leer por fotogramas", "[sequences]") {
    TempDir dir;
    const auto file = threeColors(dir);
    const std::string bytes = readFile(file);
    uint32_t size = 0;
    std::memcpy(&size, bytes.data() + 4, 4);
    CHECK(size == bytes.size() - 8);

    Bench b;
    b.graph.setTimeline({10, 24});
    const NodeId load = b.add("image_load", {{"path", toUtf8(file)}});
    const auto at = [&](int frame) { return b.cooker.cook(b.graph, load, {}, {}, frame); };
    const auto pixel = [&](int frame) { return at(frame).geometry->picture->at(16, 8); };
    CHECK(pixel(1).x() > 0.9f);
    CHECK(pixel(1).y() < 0.1f);
    CHECK(pixel(2).y() > 0.9f);
    CHECK(pixel(3).z() > 0.9f);
    CHECK(at(3).reports.at(load).state == NodeReport::State::Ok);
    // Después del final se queda en el último, y se dice.
    CHECK(pixel(8).z() > 0.9f);
    CHECK_THAT(at(8).reports.at(load).message, ContainsSubstring("3 fotogramas"));
    b.graph.setParam(load, "shift", 2);
    CHECK(pixel(1).y() > 0.9f);
}

TEST_CASE("vídeo: los problemas se explican", "[sequences]") {
    TempDir dir;
    SequenceWriter w(dir.path / "a.avi", 1, 2, 24);
    CHECK_THROWS_WITH(w.add(unitCube(), 1), ContainsSubstring("solo se guardan imágenes"));
    w.add(flat(8, 8, 1, 1, 1), 1);
    CHECK_THROWS_WITH(w.add(flat(9, 8, 1, 1, 1), 2), ContainsSubstring("mismo tamaño"));

    Bench b;
    const auto problem = [&](const std::filesystem::path& p) { return b.error(b.add("image_load", {{"path", toUtf8(p)}})); };
    CHECK_THAT(problem(dir.write("x.avi", "esto no es un video")), ContainsSubstring("no es un vídeo"));
    std::string other = readFile(threeColors(dir));
    for (size_t at = other.find("MJPG"); at != std::string::npos; at = other.find("MJPG")) other.replace(at, 4, "H264");
    CHECK_THAT(problem(dir.write("y.avi", other)), ContainsSubstring("ffmpeg"));
}

TEST_CASE("vídeo: un archivo dañado no rompe el programa", "[sequences]") {
    TempDir dir;
    const std::string good = readFile(threeColors(dir));
    Bench b;
    const NodeId load = b.add("image_load", {{"path", std::string()}});
    for (size_t i = 0; i < 260; ++i) {
        std::string bad = good;
        if (i < 230) bad[i] = char(0xff);
        else bad.resize(good.size() * (i - 230) / 30);
        b.graph.setParam(load, "path", toUtf8(dir.write("m" + std::to_string(i) + ".avi", bad)));
        const auto r = b.cook(load);  // con error o sin él, pero sin caerse
        CHECK((r.geometry != nullptr || !r.reports.at(load).message.empty()));
    }
}

TEST_CASE("VDB: solo se guardan los cubos con humo", "[sequences]") {
    TempDir dir;
    const auto smoke = [](int n, bool full) {
        auto v = std::make_shared<Volume>();
        v->size = {n, n, n};
        v->density.assign(size_t(n) * size_t(n) * size_t(n), full ? uint16_t(65535) : uint16_t(0));
        v->heat.assign(v->density.size(), 0);
        v->density[v->index(1, 2, 3)] = 65535;
        Geometry g;
        g.volumes.push_back(v);
        return g;
    };
    saveMesh(smoke(64, false), dir.path / "poco.vdb");
    saveMesh(smoke(64, true), dir.path / "mucho.vdb");
    const std::string little = readFile(dir.path / "poco.vdb"), lots = readFile(dir.path / "mucho.vdb");
    CHECK(little.substr(0, 4) == std::string("\x20\x42\x44\x56", 4));
    CHECK_THAT(little, ContainsSubstring("Tree_float_5_4_3_HalfFloat") && ContainsSubstring("density") && !ContainsSubstring("flame"));
    CHECK(lots.size() - little.size() == 511 * (64 + 65) + (64 * 64 * 64 - 1) * 2);

    CHECK_THROWS_WITH(saveMesh(unitCube(), dir.path / "no.vdb"), ContainsSubstring("solo se guarda humo"));
    // En una animación puede haber fotogramas sin humo.
    SequenceWriter w(dir.path / "s.vdb", 1, 2, 24);
    w.add(Geometry(), 1);
    w.add(smoke(16, true), 2);
    CHECK(std::filesystem::exists(dir.path / "s_0001.vdb"));
}

TEST_CASE("Los vídeos MP4 se guardan y se leen con ffmpeg") {
    TempDir dir;
    const auto file = dir.path / "vídeo.mp4";
    if (!ffmpegFound()) {
        CHECK_THROWS_WITH(SequenceWriter(file, 1, 3, 24), ContainsSubstring("ffmpeg"));
        SKIP("No está instalado ffmpeg");
    }
    SequenceWriter w(file, 1, 3, 24);
    CHECK(w.oneFile());
    w.add(flat(64, 33, 250, 10, 10), 1);
    w.add(flat(64, 33, 10, 250, 10), 2);
    w.add(flat(64, 33, 10, 10, 250), 3);
    w.finish();
    CHECK(filesIn(dir.path) == 1);  // no quedan restos
    const auto avi = playableVideo(file);
    CHECK(playableVideo(file) == avi);
    for (int k = 0; k < 3; ++k) {
        const VideoFrame f = readVideoFrame(avi, k);
        CHECK(f.count == 3);
        CHECK(f.image.width == 64);
        for (int c = 0; c < 3; ++c) CHECK(std::abs(int(f.image.rgba[size_t(4 * (10 * 64 + 30) + c)]) - (c == k ? 250 : 10)) < 12);
    }
    std::filesystem::remove(avi);
    Bench b;
    const NodeId load = b.add("image_load", {{"path", toUtf8(file)}});
    const Geometry g = b.geometry(load);
    REQUIRE(g.picture);
    CHECK(g.picture->width == 64);
    b.graph.setParam(load, "path", toUtf8(dir.write("falso.mp4", "esto no es un vídeo")));
    CHECK_THAT(b.error(load), ContainsSubstring("no ha podido leer"));
    std::filesystem::remove(playableVideo(file));
}
