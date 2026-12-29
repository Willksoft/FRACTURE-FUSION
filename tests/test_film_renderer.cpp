#include "cook_helpers.h"

#include "film_look.h"
#include "ff/bvh.h"
#include "ff/files.h"
#include "ff/look.h"
#include "ff/render/film_job.h"
#include "ff/render/film_renderer.h"
#include "ff/sequence.h"
#include "ff/sound.h"
#include "ray_tree.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <tbb/global_control.h>

#include <cmath>
#include <optional>
#include <random>
#include <set>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

SceneSettings studio() {
    SceneSettings s;
    s.hasCamera = true;
    s.camera = Vec3(0, 1.5f, 6);
    s.target = Vec3(0, 0.6f, 0);
    s.autoGround = false;
    return s;
}

/// Una caja sobre el suelo, más a la derecha cuanto mayor es `x`.
std::shared_ptr<const Geometry> boxAt(float x, const SceneSettings& s = studio()) {
    Geometry g = unitCube(Vec3(x, 0.5f, 0));
    Material m;
    m.color = Vec3(0.8f, 0.2f, 0.1f);
    setMaterial(g, m, "all");
    s.store(g);
    return std::make_shared<Geometry>(std::move(g));
}

FilmOptions small(FilmQuality quality = FilmQuality::Normal) {
    FilmOptions o;
    o.width = 96, o.height = 54;
    o.quality = quality;
    o.glow = 0;
    return o;
}

/// Diferencia media por canal, de 0 a 255.
double gap(const Image& a, const Image& b, int x0 = 0, int x1 = 96) {
    double sum = 0;
    for (int y = 0; y < a.height; ++y)
        for (int x = x0; x < x1; ++x)
            for (int k = 0; k < 3; ++k) sum += std::abs(a.pixel(x, y)[k] - b.pixel(x, y)[k]);
    return sum / (3.0 * a.height * (x1 - x0));
}

/// Película de dos planos, de cuatro fotogramas cada uno.
struct TwoShots : Bench {
    TempDir dir;
    NodeId left, right, film;
    TwoShots() {
        graph.setTimeline({8, 24});
        const auto shot = [&](Vec3 from) {
            const NodeId box = add("box", {{"center", Vec3(0, 0.5f, 0)}});
            return add("scene", {{"use_camera", true}, {"camera", from}, {"target", Vec3(0, 0.5f, 0)}}, {box});
        };
        left = shot(Vec3(-4, 2, 4)), right = shot(Vec3(4, 2, 4));
        film = add("film", {{"seconds", 4.0 / 24}}, {left, right});
    }
    FilmJobOptions options() const {
        FilmJobOptions o;
        o.image = small(FilmQuality::Draft);
        o.image.width = 48, o.image.height = 27;
        o.output = dir.path / "corto.avi";
        return o;
    }
    /// Fotogramas que ha habido que dibujar.
    int drawn(const FilmJobOptions& o, bool whole = true) {
        FilmJob job(graph, film, dir.path, o);
        FilmJob::Progress last;
        CHECK(job.run([&](const FilmJob::Progress& p) {
            CHECK(p.done >= last.done);
            last = p;
        }) == whole);
        CHECK(last.done == last.total);
        return last.done - last.reused;
    }
};

}  // namespace

TEST_CASE("árbol de rayos: da los mismos choques que el de referencia, también al mover los puntos", "[film]") {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(-1, 1);
    std::vector<Vec3> points;
    std::vector<std::array<int, 3>> triangles;
    for (int i = 0; i < 400; ++i) {
        const Vec3 c(any(random) * 3, any(random) * 3, any(random) * 3);
        for (int k = 0; k < 3; ++k) points.push_back(c + Vec3(any(random), any(random), any(random)) * 0.4f);
        triangles.push_back({3 * i, 3 * i + 1, 3 * i + 2});
    }
    RayTree tree;
    tree.build(points, triangles);
    const auto compare = [&] {
        const Bvh truth(points, triangles);
        int hits = 0;
        for (int i = 0; i < 500; ++i) {
            const Ray ray{Vec3(any(random), any(random), any(random)) * 6, Vec3(any(random), any(random), any(random)).normalized()};
            const auto wanted = truth.closest(ray);
            float t = std::numeric_limits<float>::infinity();
            int id = -1;
            tree.visit<true>(ray, t, [&](int k, float at, float, float) {
                t = at, id = k;
                return Meet::Keep;
            });
            CHECK(id == wanted.triangle);
            if (id < 0) continue;
            CHECK(t == Approx(wanted.t).epsilon(1e-4).margin(1e-5));
            ++hits;
        }
        CHECK(hits > 25);
    };
    compare();
    for (Vec3& p : points) p += Vec3(std::sin(p.y()), 0, std::cos(p.x())) * 0.3f;  // un poco: se ajusta
    tree.move(points, triangles);
    compare();
    std::shuffle(points.begin(), points.end(), random);  // del todo: se rehace
    tree.move(points, triangles);
    compare();
}

TEST_CASE("aspecto de cine: el tono no se quema, no se invierte y deja el negro en negro", "[film]") {
    CHECK(filmTone(Vec3::Zero()).norm() < 1e-4f);
    float last = -1;
    for (float light = 0.001f; light < 200; light *= 1.3f) {
        const float v = filmTone(Vec3::Constant(light)).y();
        CHECK(v > last);
        CHECK(v <= 1);
        last = v;
    }
    CHECK(filmTone(Vec3::Constant(0.18f)).y() == Approx(0.18).margin(0.08));
    // Un rojo muy fuerte se aclara, como en la película, pero sigue siendo rojo.
    const Vec3 strong = filmTone(Vec3(30, 1, 1)), weak = filmTone(Vec3(0.3f, 0.01f, 0.01f));
    CHECK(strong.x() > strong.y());
    CHECK(strong.y() / strong.x() > weak.y() / weak.x());
}

TEST_CASE("película: lo que está quieto no parpadea y se parece a un render largo", "[film]") {
    for (const auto quality : {FilmQuality::Draft, FilmQuality::Normal}) {
        INFO(filmQualityName(quality));
        FilmRenderer film(small(quality));
        Image before, now;
        for (int i = 0; i < 6; ++i) before = std::move(now), now = film.frame(boxAt(0), {});
        CHECK(gap(before, now) < 0.5);
        CHECK(film.stats().reused > 0.95);
        FilmOptions fine = small(FilmQuality::Cinema);
        FilmRenderer good(fine);
        Image truth;
        for (int i = 0; i < 6; ++i) truth = good.frame(boxAt(0), {});
        CHECK(gap(now, truth) < 3);
    }
}

TEST_CASE("película: se repite con cualquier número de hilos", "[film]") {
    const auto make = [](size_t threads) {
        const tbb::global_control limit(tbb::global_control::max_allowed_parallelism, threads);
        FilmRenderer film(small());
        Image im;
        for (int i = 0; i < 3; ++i) im = film.frame(boxAt(float(i) * 0.1f), {});
        return im.rgba;
    };
    CHECK(make(1) == make(4));
}

TEST_CASE("película: lo que se mueve deja estela y no deja fantasmas", "[film]") {
    // Rápido: medio metro por fotograma.
    const auto run = [](float shutter) {
        FilmOptions o = small();
        o.shutter = shutter;
        FilmRenderer film(o);
        Image im;
        for (int i = 0; i < 5; ++i) im = film.frame(boxAt(-2 + float(i) * 0.5f), {});
        return im;
    };
    const Image crisp = run(0), blurred = run(0.5f);
    // Cuántos píxeles de una fila que cruza la caja quedan a medias entre ella y el suelo.
    const auto between = [](const Image& im) {
        int n = 0;
        for (int x = 0; x < im.width; ++x) n += im.pixel(x, 27)[1] > 75 && im.pixel(x, 27)[1] < 155;
        return n;
    };
    CHECK(between(crisp) <= 2);
    CHECK(between(blurred) >= between(crisp) + 2);
    // Donde ya no está la caja, el fondo es como si nunca hubiera pasado.
    FilmRenderer still(small());
    Image rest;
    for (int i = 0; i < 5; ++i) rest = still.frame(boxAt(0), {});
    CHECK(gap(crisp, rest, 0, 24) < 3);
}

TEST_CASE("película: lo que se va no queda impreso en un fondo algo desenfocado", "[film]") {
    // Enfocada más cerca: tanto quien pasa como la pared salen un poco borrosos.
    const auto at = [](float x) {
        SceneSettings s = studio();
        s.camera = Vec3(0, 1, 5), s.target = Vec3(0, 1, 3);
        s.aperture = 0.04f;
        Geometry g = unitCube(Vec3(x, 1, 0.3f));
        Material skin;
        skin.color = Vec3(0.7f, 0.5f, 0.4f);
        setMaterial(g, skin, "all");
        Geometry wall = Geometry::fromPolygons({Vec3(-10, -10, -2), Vec3(10, -10, -2), Vec3(10, 10, -2), Vec3(-10, 10, -2)}, {0, 4}, {0, 1, 2, 3});
        Material cloth;
        cloth.color = Vec3(0.02f, 0.03f, 0.04f);
        setMaterial(wall, cloth, "all");
        g.append(wall);
        s.store(g);
        return std::make_shared<Geometry>(std::move(g));
    };
    const auto last = [&](float from, float step) {
        FilmOptions o = small();
        o.shutter = 0;
        FilmRenderer film(o);
        Image im;
        for (int i = 0; i < 16; ++i) im = film.frame(at(from + float(std::max(i - 5, 0)) * step), {});
        return im;
    };
    const Image passed = last(-0.65f, 0.1f), never = last(0.35f, 0);
    int worst = 0;
    for (int y = 8; y < 46; ++y)
        for (int x = 10; x < 40; ++x) worst = std::max(worst, std::abs(int(passed.pixel(x, y)[0]) - int(never.pixel(x, y)[0])));
    INFO("Diferencia mayor: " << worst);
    CHECK(worst < 12);
}

TEST_CASE("película: si cambia la luz, se nota enseguida", "[film]") {
    SceneSettings dark = studio();
    dark.sun = 0;
    dark.sky = 0.2f;
    FilmRenderer film(small());
    Image im;
    for (int i = 0; i < 6; ++i) im = film.frame(boxAt(0), {});
    const Image lit = im;
    for (int i = 0; i < 3; ++i) im = film.frame(boxAt(0, dark), {});
    FilmRenderer fresh(small());
    Image wanted;
    for (int i = 0; i < 3; ++i) wanted = fresh.frame(boxAt(0, dark), {});
    CHECK(gap(im, wanted) < 0.1 * gap(lit, wanted) + 1);
}

TEST_CASE("película: se puede parar, y los tamaños imposibles se rechazan", "[film]") {
    FilmOptions o = small();
    o.width = 0;
    CHECK_THROWS_AS(FilmRenderer(o), std::invalid_argument);
    FilmRenderer film(small());
    std::stop_source stop;
    stop.request_stop();
    CHECK_THROWS_AS(film.frame(boxAt(0), {}, stop.get_token()), std::runtime_error);
    film.cut();
    CHECK(film.frame(boxAt(0), {}).width == 96);
    CHECK(film.frame(std::make_shared<Geometry>(), {}).width == 96);  // una escena vacía también vale
    CHECK(filmQualityNamed("cine") == FilmQuality::Cinema);
    CHECK_FALSE(filmQualityNamed("mejor"));
}

TEST_CASE("trabajo de película: sigue por donde iba y solo repite lo que cambia", "[film]") {
    TwoShots b;
    CHECK(b.drawn(b.options()) == 8);
    CHECK(std::filesystem::file_size(b.dir.path / "corto.avi") > 1000);
    CHECK(b.drawn(b.options()) == 0);
    // Un corte a mitad: faltan dos fotogramas, y otro se quedó sin su nota.
    const auto folder = b.dir.path / "corto.avi.fotogramas";
    REQUIRE(std::filesystem::is_directory(folder));
    std::filesystem::remove(folder / "000003.png");
    std::filesystem::remove(folder / "000006.txt");
    CHECK(b.drawn(b.options()) == 2);
    // El segundo plano cambia: el primero se conserva.
    b.graph.setParam(b.right, "camera", Vec3(3, 2, 4));
    CHECK(b.drawn(b.options()) == 4);
    // Otra receta con el mismo resultado no obliga a dibujar nada.
    const NodeId same = b.add("transform", {}, {b.left});
    REQUIRE(b.graph.connect(same, b.film, 0));
    CHECK(b.drawn(b.options()) == 0);
    // Con otro tamaño, todo es nuevo.
    auto larger = b.options();
    larger.image.width = 64;
    CHECK(b.drawn(larger) == 8);
}

TEST_CASE("trabajo de película: se reparte en partes que después se juntan", "[film]") {
    TwoShots b;
    int total = 0;
    for (int part = 1; part <= 3; ++part) {
        auto o = b.options();
        o.part = part, o.parts = 3;
        total += b.drawn(o, false);
        CHECK_FALSE(std::filesystem::exists(o.output));
    }
    CHECK(total == 8);
    CHECK(b.drawn(b.options()) == 0);
    CHECK(std::filesystem::exists(b.dir.path / "corto.avi"));
    // Sin interrupciones ni partes sale casi igual: solo cambia un poco el grano.
    const Image parts = loadImage(b.dir.path / "corto.avi.fotogramas" / "000007.png");
    auto o = b.options();
    o.output = b.dir.path / "seguido.avi";
    CHECK(b.drawn(o) == 8);
    CHECK(gap(parts, loadImage(b.dir.path / "seguido.avi.fotogramas" / "000007.png"), 0, 48) < 2);
}

TEST_CASE("trabajo de película: los errores se explican y se puede parar", "[film]") {
    TwoShots b;
    auto o = b.options();
    o.part = 4, o.parts = 3;
    CHECK_THROWS_WITH(FilmJob(b.graph, b.film, {}, o), ContainsSubstring("1/3"));
    o = b.options();
    o.first = 5, o.last = 2;
    CHECK_THROWS_AS(FilmJob(b.graph, b.film, {}, o), std::invalid_argument);
    CHECK_THROWS_AS(FilmJob(b.graph, kNoNode, {}, b.options()), std::invalid_argument);

    std::stop_source stop;
    FilmJob job(b.graph, b.film, b.dir.path, b.options());
    CHECK_THROWS_WITH(job.run([&](const FilmJob::Progress& p) { if (p.done == 3) stop.request_stop(); }, stop.get_token()), ContainsSubstring("interrumpido"));
    CHECK(b.drawn(b.options()) == 5);  // los tres primeros se conservan

    const NodeId broken = b.add("scene");
    b.graph.disconnect(b.film, 1);
    REQUIRE(b.graph.connect(broken, b.film, 1));
    FilmJob bad(b.graph, b.film, b.dir.path, b.options());
    CHECK_THROWS_WITH(bad.run(), ContainsSubstring("Fotograma"));
}

TEST_CASE("trabajo de película: las composiciones se encajan", "[film]") {
    Bench b;
    const TempDir dir;
    b.graph.setTimeline({2, 24});
    savePng(Image{8, 8, std::vector<uint8_t>(256, 255)}, dir.path / "blanco.png");
    const NodeId picture = b.add("image_load", {{"path", toUtf8(dir.path / "blanco.png")}});
    FilmJobOptions o;
    o.image.width = 64, o.image.height = 36;
    o.output = dir.path / "f.png";
    FilmJob job(b.graph, picture, dir.path, o);
    CHECK(job.run());
    const Image im = loadImage(dir.path / "f_0002.png");
    CHECK(im.width == 64);
    CHECK(im.pixel(2, 18)[0] == 0);  // bandas negras a los lados
    CHECK(im.pixel(32, 18)[0] == 255);
}

TEST_CASE("trabajo de película: el vídeo lleva su sonido, y si falta se sabe antes de dibujar", "[film]") {
    TwoShots b;
    saveWav(Sound{48000, 1, std::vector<float>(24000, 0.25f)}, b.dir.path / "tono.wav");
    const NodeId heard = b.add("sound", {{"file", std::string("tono.wav")}}, {b.film});
    FilmJobOptions o = b.options();
    o.output = b.dir.path / "mudo.avi";
    CHECK(FilmJob(b.graph, b.film, b.dir.path, o).run());
    const auto silent = std::filesystem::file_size(o.output);
    o.output = b.dir.path / "corto.avi";
    o.subtitles = true;
    CHECK(FilmJob(b.graph, heard, b.dir.path, o).run());
    // Ocho fotogramas a 24 son 16 000 muestras, en estéreo y de 16 bits.
    CHECK(std::filesystem::file_size(o.output) > silent + 60000);
    CHECK(std::filesystem::exists(b.dir.path / "corto.srt"));

    std::filesystem::remove(b.dir.path / "tono.wav");
    o.output = b.dir.path / "otro.avi";
    int frames = 0;
    FilmJob missing(b.graph, heard, b.dir.path, o);
    CHECK_THROWS_AS(missing.run([&](const FilmJob::Progress& p) { frames += p.done; }), std::runtime_error);
    CHECK(frames == 0);
    o.output = b.dir.path / "imagen.png";
    CHECK_THROWS_AS(FilmJob(b.graph, heard, b.dir.path, o), std::invalid_argument);
}
