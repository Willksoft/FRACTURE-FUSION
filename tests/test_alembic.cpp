// Leer y guardar animaciones de Alembic.
#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/look.h"
#include "ff/sequence.h"
#include "formats/alembic.h"

#include <catch2/catch_test_macros.hpp>

using namespace ff;
using namespace fftest;

namespace {

const auto quiet = [](std::string) {};

bool close(const Vec3& a, const Vec3& b, float margin = 2e-3f) { return (a - b).cwiseAbs().maxCoeff() < margin; }

Bounds pieceBounds(const Geometry& g, int32_t piece) {
    Bounds b;
    const auto& of = *g.points.find<int32_t>(attr::piece);
    for (size_t i = 0; i < of.size(); ++i)
        if (of[i] == piece) b.expand(g.positions()[i]);
    return b;
}

/// Volumen encerrado: positivo si las caras miran hacia fuera.
double inside(const Geometry& g) {
    double sum = 0;
    for (size_t f = 0; f < g.primCount(); ++f) {
        const auto v = g.prim(f);
        for (size_t k = 1; k + 1 < v.size(); ++k) sum += g.positions()[size_t(v[0])].cast<double>().dot(g.positions()[size_t(v[k])].cast<double>().cross(g.positions()[size_t(v[k + 1])].cast<double>()));
    }
    return sum / 6;
}

}  // namespace

TEST_CASE("Alembic: un archivo de Blender se lee con sus movimientos") {
    // Un cubo que se desplaza y gira, una esfera que se estira dentro de un grupo girado, y una cámara.
    const formats::AbcFile file(FF_TEST_DATA "/blender.abc");
    CHECK(std::abs(file.start() - 1 / 24.) < 1e-9);
    CHECK(std::abs(file.end() - 8 / 24.) < 1e-9);
    // Medidas que da Blender en el fotograma 5, con su Z hacia arriba.
    const Geometry g = file.at(5 / 24., quiet);
    CHECK(g.pointCount() == 50);
    CHECK(inside(g) > 0);
    const auto turned = [](float x, float y, float z) { return Vec3(x, z, -y); };
    const Bounds cube = pieceBounds(g, 0), ball = pieceBounds(g, 1);
    CHECK(close(cube.min, turned(2.314f, 2.961f, 2.5f)));
    CHECK(close(cube.max, turned(4.5373f, 1.039f, 3.5f)));
    CHECK(close(ball.min, turned(-0.7139f, 0.7345f, -0.0529f)));
    CHECK(close(ball.max, turned(0.7139f, -0.7345f, 2.0529f)));
    const SceneSettings s = SceneSettings::of(g);
    REQUIRE(s.hasCamera);
    CHECK(close(s.camera, turned(0, -8, 2)));
    CHECK(std::abs(s.fov - 22.895f) < 0.02f);  // 50 mm en 1920×1080
    CHECK(std::abs(s.roll) < 1e-3f);
    CHECK(close((s.target - s.camera).normalized(), Vec3(0, 0, -1)));
    // Entre dos fotogramas, a medio camino.
    const Vec3 a = pieceBounds(file.at(5 / 24., quiet), 0).center(), b = pieceBounds(file.at(6 / 24., quiet), 0).center();
    CHECK(close(pieceBounds(file.at(5.5 / 24, quiet), 0).center(), (a + b) / 2, 1e-4f));
}

TEST_CASE("Alembic: lo guardado se vuelve a leer igual") {
    TempDir dir;
    Bench b;
    const NodeId box = b.add("box"), red = b.add("material", {{"color", Vec3(0.8f, 0.2f, 0.1f)}}, {box});
    Geometry first = b.geometry(red);
    Geometry second = first;
    for (Vec3& p : second.editPositions()) p.y() += 2;
    Geometry third = b.geometry(b.add("sphere", {{"rings", 6}, {"segments", 8}}));  // otras caras
    Geometry dots = Geometry::fromPoints({Vec3(5, 0, 0), Vec3(6, 1, 0)});
    dots.points.edit<float>(attr::size) = {0.25f, 0.5f};
    third.append(dots);
    SequenceWriter w(dir.path / "a.abc", 10, 13, 25);
    CHECK(w.oneFile());
    for (const Geometry* g : {&first, &second, &second, &third}) w.add(*g, 10);
    w.finish();

    const formats::AbcFile file(dir.path / "a.abc");
    CHECK(std::abs(file.start() - 0.4) < 1e-9);
    CHECK(std::abs(file.end() - 0.52) < 1e-9);
    const Geometry one = file.at(0.4, quiet), half = file.at(0.42, quiet), four = file.at(0.52, quiet);
    REQUIRE(one.pointCount() == first.pointCount());  // las partículas aún no se ven
    CHECK(close(one.bounds().min, first.bounds().min, 1e-6f));
    CHECK(close(half.bounds().center(), first.bounds().center() + Vec3(0, 1, 0), 1e-5f));
    CHECK(std::abs(inside(one) - inside(first)) < 1e-5);
    CHECK(close(Materials(one).prim(0).color, Vec3(0.8f, 0.2f, 0.1f), 1e-3f));
    CHECK(four.primCount() == third.primCount());
    CHECK(four.pointCount() == third.pointCount());
    CHECK(four.points.find<float>(attr::size)->back() == 0.5f);
    CHECK(close(four.positions().back(), Vec3(6, 1, 0), 1e-6f));
    // Cuando las caras cambian no se mezclan los puntos.
    CHECK(file.at(0.5, quiet).pointCount() == first.pointCount());

    const NodeId load = b.add("import_alembic", {{"path", toUtf8(dir.path / "a.abc")}, {"scale", 0.5}, {"up", std::string("z")}});
    const Geometry node = b.geometry(load);
    CHECK(node.pointCount() == first.pointCount());
    CHECK(close(node.bounds().size(), Vec3(first.bounds().size() / 2), 1e-5f));
    CHECK_FALSE(b.error(b.add("import_obj", {{"path", toUtf8(dir.path / "a.abc")}})).empty());
    CHECK_THROWS(saveResult(Geometry(), dir.path / "nada.abc"));
    CHECK_FALSE(std::filesystem::exists(dir.path / "nada.abc"));
}

TEST_CASE("Alembic: un archivo dañado da un error y no un fallo") {
    TempDir dir;
    const std::string whole = readFile(std::filesystem::path(FF_TEST_DATA "/blender.abc"));
    int number = 0, refused = 0;
    const auto attempt = [&](const std::string& bytes) {
        try {
            const formats::AbcFile file(dir.write("malo" + std::to_string(++number) + ".abc", bytes));
            file.at(0.2, quiet);
            return true;
        } catch (const std::runtime_error&) {
            ++refused;
            return false;
        }
    };
    CHECK(attempt(whole));
    for (size_t cut : {size_t(0), size_t(12), size_t(400), whole.size() / 2, whole.size() - 30}) CHECK_FALSE(attempt(whole.substr(0, cut)));
    for (size_t i = 0; i < whole.size(); i += 61) {
        std::string bad = whole;
        bad[i] = char(bad[i] ^ 0xa5);
        attempt(bad);
    }
    CHECK(refused > 20);
}
