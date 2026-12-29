#include "cook_helpers.h"

#include "ff/likeness.h"
#include "ff/look.h"
#include "ff/texture.h"
#include "image3d/raster.h"
#include "image3d/shape.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace ff;
using namespace ff::image3d;
using namespace fftest;
using likeness::View;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

Geometry made(const std::string& parts) {
    Bench b;
    return b.geometry(b.add("object", {{"parts", parts}}));
}

/// Lo que saldría en una foto del objeto desde ese lado, sobre un fondo liso o transparente.
Picture photo(const Geometry& g, View view, bool plain = false, int tall = 300) {
    const Bounds box = g.bounds();
    const Ortho camera = Ortho::around(view, box, box.size().y() / float(tall), 20);
    const TriMesh mesh = triangulate(g);
    const Seen seen = rasterize(g.positions(), mesh.tris, camera);
    const auto color = surfaceColors(g, mesh, seen);
    Picture p(camera.width, camera.height);
    for (size_t i = 0; i < color.size(); ++i) {
        if (const Vec3 c = toLinear(color[i]); seen.tri[i] >= 0) p.color[i] = Vec4(c.x(), c.y(), c.z(), 1);
        else if (plain) p.color[i] = Vec4(0.8f, 0.8f, 0.82f, 1);
    }
    return p;
}

const auto quietly = [](const std::string&) {};

Views views(const Geometry& g, bool side, bool back, bool top) {
    const auto cut = [&](View v) { return cutOut(photo(g, v), Cut::Auto, "La foto", {}, quietly); };
    Views out{cut(View::Front), {}, {}, {}};
    if (side) out.side = cut(View::Right);
    if (back) out.back = cut(View::Back);
    if (top) out.top = cut(View::Top);
    return out;
}

double iou(const Geometry& reference, const Geometry& model, View view) {
    return likeness::compare(photo(reference, view), model, {.view = view, .pixels = 300, .sheet = false}).silhouette;
}

const char* kMug = "cilindro 0 0 0 0,04 0,1 ceramica roja\n"
                   "tubo 0,006 0,036 0,08 0 0,062 0,08 0 0,07 0,05 0 0,062 0,022 0 0,036 0,022 0 ceramica roja";
const char* kTable = "caja 0 0,68 0 1,2 0,06 0,7 madera\n"
                     "caja -0,55 0 0,3 0,06 0,68 0,06 madera\ncaja 0,55 0 0,3 0,06 0,68 0,06 madera\n"
                     "caja -0,55 0 -0,3 0,06 0,68 0,06 madera\ncaja 0,55 0 -0,3 0,06 0,68 0,06 madera";

}  // namespace

TEST_CASE("de imagen a 3D: con frente y lado se recupera el volumen de una taza y el hueco del asa", "[image3d]") {
    const Geometry mug = made(kMug);
    ShapeInfo info;
    const Geometry g = shapeFrom(views(mug, true, false, false), {.height = mug.bounds().size().y(), .detail = 110}, {}, quietly, &info);
    CHECK(isClosed(g));
    CHECK(signedVolume(g) == Approx(signedVolume(mug)).epsilon(0.05));
    CHECK(g.bounds().min.y() == 0);
    CHECK(iou(mug, g, View::Front) > 0.97);
    CHECK(iou(mug, g, View::Right) > 0.97);
    // Un agujero pasante: característica de Euler 0.
    size_t edges = g.vertexCount() / 2;
    CHECK(int64_t(g.pointCount()) - int64_t(edges) + int64_t(g.primCount()) == 0);
    // El asa sale con su grosor, no con el del cuerpo.
    float deepest = 0;
    for (const Vec3& p : g.positions())
        if (p.x() - g.bounds().min.x() > 0.092f) deepest = std::max(deepest, std::abs(p.z()));
    CHECK(deepest < 0.014f);
}

TEST_CASE("de imagen a 3D: una taza hueca se abre por arriba, con su fondo y su pared, y el asa sigue maciza", "[image3d]") {
    const Geometry mug = made(kMug);
    const Views photos = views(mug, true, false, false);
    const float tall = mug.bounds().size().y();
    const Geometry full = shapeFrom(photos, {.height = tall, .detail = 110}, {}, quietly);
    Geometry g = shapeFrom(photos, {.height = tall, .detail = 110, .hollow = 0.004f}, {}, quietly);
    CHECK(isClosed(g));
    CHECK(iou(mug, g, View::Front) > 0.97);
    // El hueco es un cilindro de radio 36 mm que empieza a 4 mm del suelo.
    const double cavity = kPi * 0.036 * 0.036 * (double(tall) - 0.004);
    CHECK(signedVolume(full) - signedVolume(g) == Approx(cavity).epsilon(0.08));
    // Dentro, el fondo; y nada entre el fondo y la boca.
    float floor_ = 0;
    for (const Vec3& p : g.positions())
        if (std::hypot(p.x() + 0.5f * (mug.bounds().size().x() - 0.08f), p.z()) < 0.02f && p.y() > 0.001f) floor_ = std::max(floor_, p.y());
    CHECK(floor_ == Approx(0.004f).margin(0.0015f));
    paintFrom(g, photos, 0.5f, {}, false, true);
    CHECK(isClosed(g));
}

TEST_CASE("de imagen a 3D: una botella hueca conserva el cuello, y un hueco mal puesto no la rompe", "[image3d]") {
    const Geometry bottle = made("cilindro 0 0 0 0,05 0,15 vidrio\ncilindro 0 0,15 0 0,02 0,08 vidrio");
    const Views photos = views(bottle, false, false, false);
    const ShapeOptions options{.height = 0.23f, .detail = 120};
    const Geometry full = shapeFrom(photos, options, {}, quietly);
    ShapeOptions thin = options, thick = options;
    thin.hollow = 0.005f, thick.hollow = 0.03f;
    const Geometry g = shapeFrom(photos, thin, {}, quietly);
    CHECK(isClosed(g));
    CHECK(iou(bottle, g, View::Front) > 0.96);
    const double cavity = kPi * (0.045 * 0.045 * 0.14 + 0.015 * 0.015 * 0.085);
    CHECK(signedVolume(full) - signedVolume(g) == Approx(cavity).epsilon(0.12));
    // Una pared más gorda que el cuello no deja hueco al que llegar.
    CHECK(isClosed(shapeFrom(photos, thick, {}, quietly)));
}

TEST_CASE("de imagen a 3D: una maceta vista un poco desde arriba sale con su forma y sin la boca pintada", "[image3d]") {
    // Un cilindro de radio 80 y 120 de alto visto con la boca abierta en una elipse de 20: gris por fuera, claro por dentro.
    Picture p(220, 220);
    const auto put = [&](int x, int y, float v) { p.color[p.index(x, y)] = Vec4(v, v, v * 0.6f, 1); };
    for (int y = 0; y < 220; ++y)
        for (int x = 0; x < 220; ++x) {
            const float a = float(x) - 109.5f, arc = std::abs(a) < 80 ? 20 * std::sqrt(1 - a * a / 6400) : -1;
            if (arc < 0) continue;
            if (float(y) > 50 - arc && float(y) < 170 + arc) put(x, y, 0.2f);
            if (float(y) > 50 - arc && float(y) < 50 + arc) put(x, y, 0.7f);
        }
    const Cutout seen = cutOut(p, Cut::Auto, "La foto", {}, quietly);
    const auto straight = upright(seen);
    REQUIRE(straight);
    CHECK(straight->photo.objectWidth() / straight->photo.objectHeight() == Approx(160.0 / 120).epsilon(0.05));
    REQUIRE(straight->lining);
    CHECK(straight->lining->x() > straight->photo.sample(0.5f, 0.02f).x() + 0.2f);
    // Lo que ya está a su altura no se toca.
    CHECK_FALSE(upright(views(made("cilindro 0 0 0 0,05 0,15 ceramica"), false, false, false).front));
    CHECK_FALSE(upright(views(made(kTable), false, false, false).front));
}

TEST_CASE("de imagen a 3D: una mesa conserva las cuatro patas", "[image3d]") {
    const Geometry table = made(kTable);
    const Geometry g = shapeFrom(views(table, true, true, false), {.height = table.bounds().size().y(), .roundness = 0.2f, .detail = 120}, {}, quietly);
    CHECK(isClosed(g));
    CHECK(signedVolume(g) == Approx(signedVolume(table)).epsilon(0.12));
    CHECK(iou(table, g, View::Front) > 0.95);
    CHECK(iou(table, g, View::Right) > 0.95);
    // En el suelo hay cuatro apoyos, uno por esquina.
    int corners = 0;
    for (const auto& [sx, sz] : {std::pair{1, 1}, {1, -1}, {-1, 1}, {-1, -1}})
        corners += std::any_of(g.positions().begin(), g.positions().end(), [&](const Vec3& p) { return p.y() == 0 && p.x() * float(sx) > 0.4f && p.z() * float(sz) > 0.2f; });
    CHECK(corners == 4);
    CHECK(std::none_of(g.positions().begin(), g.positions().end(), [](const Vec3& p) { return p.y() < 0.5f && std::abs(p.x()) < 0.4f; }));
}

TEST_CASE("de imagen a 3D: un sillón con brazos no lleva una mesa entre ellos y tiene cuatro patas, no ocho", "[image3d]") {
    const Geometry chair = made("caja 0 0,4 0 0,7 0,1 0,6 madera\ncaja 0 0,5 -0,26 0,5 0,6 0,08 madera\n"
                                "caja 0,31 0,68 0,02 0,08 0,05 0,48 madera espejo\ncaja 0,31 0,5 0,2 0,06 0,18 0,06 madera espejo\n"
                                "caja 0,31 0 0,25 0,06 0,4 0,06 madera espejo\ncaja 0,2 0 -0,25 0,06 0,4 0,06 madera espejo");
    const Geometry g = shapeFrom(views(chair, true, false, false), {.height = chair.bounds().size().y(), .roundness = 0.2f, .detail = 140}, {}, quietly);
    CHECK(isClosed(g));
    CHECK(signedVolume(g) == Approx(signedVolume(chair)).epsilon(0.1));
    CHECK(iou(chair, g, View::Front) > 0.95);
    CHECK(iou(chair, g, View::Right) > 0.95);
    CHECK(iou(chair, g, View::Top) > 0.95);
    const auto anyIn = [&](const Vec3& from, const Vec3& to) {
        return std::any_of(g.positions().begin(), g.positions().end(), [&](const Vec3& p) { return (p.array() > from.array()).all() && (p.array() < to.array()).all(); });
    };
    CHECK_FALSE(anyIn({-0.22f, 0.53f, -0.18f}, {0.22f, 1, 0.3f}));   // aire entre los brazos
    CHECK(anyIn({0.26f, 0.66f, -0.2f}, {0.36f, 0.75f, 0.3f}));       // y los brazos, en su sitio
    CHECK_FALSE(anyIn({0.27f, -1, -0.3f}, {0.36f, 0.3f, -0.2f}));    // la pata de fuera no se repite detrás
    CHECK_FALSE(anyIn({0.16f, -1, 0.2f}, {0.24f, 0.3f, 0.3f}));      // ni la de dentro, delante
}

TEST_CASE("de imagen a 3D: con una sola foto sale entero, cerrado y simétrico", "[image3d]") {
    const Geometry vase = made("torno 0 0 0 0,05 0 0,09 0,1 0,04 0,2 0,05 0,25 ceramica azul");
    ShapeInfo info;
    const Geometry g = shapeFrom(views(vase, false, false, false), {.height = 0.25f, .detail = 100}, {}, quietly, &info);
    CHECK(info.turned);
    CHECK(isClosed(g));
    CHECK(signedVolume(g) == Approx(signedVolume(vase)).epsilon(0.05));
    CHECK(info.depth == Approx(info.width).epsilon(0.03));
    CHECK(iou(vase, g, View::Right) > 0.96);
    // Lo que no es un torno se hincha: una cápsula tumbada sale redonda.
    const Geometry pill = made("tubo 0,1 -0,3 0,1 0 0 0,1 0 0,3 0,16 0 plastico");
    const Geometry h = shapeFrom(views(pill, false, false, false), {.height = pill.bounds().size().y(), .symmetric = 0, .detail = 100, .relief = false}, {}, quietly, &info);
    CHECK_FALSE(info.turned);
    CHECK(isClosed(h));
    CHECK(signedVolume(h) == Approx(signedVolume(pill)).epsilon(0.12));
    // Mitades iguales.
    const Geometry pair = shapeFrom(views(made("esfera -0,2 0,1 0 0,1\nesfera 0,2 0,1 0 0,1\ncaja 0 0,05 0 0,4 0,1 0,1"), false, false, false), {.height = 0.2f, .symmetric = 1, .detail = 80, .relief = false}, {}, quietly);
    CHECK(pair.bounds().min.x() == Approx(-pair.bounds().max.x()).margin(1e-4));
}

TEST_CASE("de imagen a 3D: los colores de cada foto caen en su lado", "[image3d]") {
    const Geometry block = made("caja 0 0 0,05 0,2 0,2 0,1 plastico rojo redondo 0\ncaja 0 0 -0,05 0,2 0,2 0,1 plastico azul redondo 0");
    const Views v = views(block, true, true, false);
    Geometry g = shapeFrom(v, {.height = 0.2f, .roundness = 0, .detail = 60}, {}, quietly);
    paintFrom(g, v, 0.5f, {});
    CHECK(Materials(g).prim(0).texture != 0);
    CHECK(likeness::compare(photo(block, View::Front), g, {.view = View::Front, .sheet = false}).color < 3);
    CHECK(likeness::compare(photo(block, View::Back), g, {.view = View::Back, .sheet = false}).color < 3);
    CHECK(likeness::compare(photo(block, View::Right), g, {.view = View::Right, .sheet = false}).color < 6);
}

TEST_CASE("de imagen a 3D: el fondo liso se quita solo y los errores dicen qué pasa", "[image3d]") {
    const Geometry mug = made(kMug);
    const Cutout plain = cutOut(photo(mug, View::Front, true), Cut::Auto, "La foto", {}, quietly), clear = cutOut(photo(mug, View::Front), Cut::Auto, "La foto", {}, quietly);
    CHECK(plain.width == clear.width);
    size_t different = 0;
    for (size_t i = 0; i < std::min(plain.inside.size(), clear.inside.size()); ++i) different += plain.inside[i] != clear.inside[i];
    CHECK(double(different) < 0.01 * double(clear.inside.size()));

    CHECK_THROWS_WITH(cutOut(Picture(64, 64), Cut::Auto, "La foto de lado", {}, quietly), ContainsSubstring("La foto de lado") && ContainsSubstring("vacía"));
    Picture flat(64, 64);
    std::fill(flat.color.begin(), flat.color.end(), Vec4(0.5f, 0.5f, 0.5f, 1));
    CHECK_THROWS_WITH(cutOut(flat, Cut::Auto, "La foto", {}, quietly), ContainsSubstring("no se distingue ningún objeto"));
    CHECK_THROWS_WITH(cutOut(flat, Cut::Ready, "La foto", {}, quietly), ContainsSubstring("no tiene transparencia"));

    Bench b;
    CHECK_THAT(b.error(b.add("image_to_3d")), ContainsSubstring("Elige la foto de frente"));
    CHECK_FALSE(b.error(b.add("image_to_3d", {{"front", std::string("no-existe.png")}})).empty());
}

TEST_CASE("de imagen a 3D: el nodo coloca, gira y da el tamaño", "[image3d]") {
    const TempDir dir;
    savePicture(photo(made(kMug), View::Front), dir.path / "taza.png");
    Bench b;
    const Geometry g = b.geometry(b.add("image_to_3d", {{"front", (dir.path / "taza.png").string()}, {"height", 0.1}, {"detail", 64}, {"position", Vec3(1, 2, 3)}, {"size", 2.0}, {"turn", 90.0}}));
    CHECK(g.bounds().min.y() == Approx(2).margin(1e-3));
    CHECK(g.bounds().size().y() == Approx(0.2).epsilon(0.03));
    CHECK(g.bounds().center().x() == Approx(1).margin(0.02));
    CHECK(g.bounds().size().z() > g.bounds().size().x());  // el asa, ahora hacia el fondo
}

TEST_CASE("compara: igual es igual, y lo distinto sale con su medida", "[image3d]") {
    const Geometry table = made(kTable);
    const auto same = likeness::compare(photo(table, View::Front), table);
    CHECK(same.silhouette > 0.97);
    CHECK(same.edge < 0.4);
    CHECK(same.color < 2);
    CHECK(same.good());
    CHECK(same.sheet.width > 2 * 480);

    // A la mesa le falta una pata y le sobra una caja encima del tablero.
    const Geometry wrong = made("caja 0 0,68 0 1,2 0,06 0,7 madera\ncaja -0,55 0 0,3 0,06 0,68 0,06 madera azul");
    const auto report = likeness::compare(photo(table, View::Front), wrong, {.sheet = false});
    CHECK(report.silhouette < 0.85);
    REQUIRE_FALSE(report.mismatches.empty());
    const auto& worst = report.mismatches.front();
    CHECK(worst.missing);
    CHECK(worst.from.x() == Approx(0.52).margin(0.02));
    CHECK(worst.to.x() == Approx(0.58).margin(0.02));
    CHECK_THAT(worst.text, ContainsSubstring("Falta forma en X de 0,5"));
    REQUIRE_FALSE(report.tints.empty());
    CHECK(report.tints.front().difference > 12);
    CHECK_THAT(report.text(), ContainsSubstring("Silueta 0,"));
    CHECK_THROWS_WITH(likeness::compare(photo(table, View::Front), Geometry()), ContainsSubstring("no tiene caras"));
}

TEST_CASE("compara: cada lado mira hacia donde dice", "[image3d]") {
    // Una marca roja a la derecha, delante y arriba; en cada vista tiene que caer en su sitio.
    const Geometry g = made("caja 0 0 0 1 1 1 plastico blanco redondo 0\ncaja 0,55 0,7 0,2 0,1 0,2 0,2 plastico rojo redondo 0");
    for (const View v : {View::Front, View::Right, View::Left, View::Back, View::Top}) {
        INFO(likeness::nameOf(v));
        CHECK(likeness::compare(photo(g, v), g, {.view = v, .sheet = false}).color < 2);
    }
    const Picture front = photo(g, View::Front), side = photo(g, View::Right);
    CHECK(front.at(front.width - 22, 60).x() > 5 * front.at(front.width - 22, 60).z());
    CHECK(side.at(int(0.3f * float(side.width)), 60).x() > 5 * side.at(int(0.3f * float(side.width)), 60).z());
    CHECK(likeness::viewNamed("Atrás") == View::Back);
    CHECK_FALSE(likeness::viewNamed("dentro"));
}

TEST_CASE("ajusta: un boceto con las medidas mal acaba en su sitio", "[image3d]") {
    const Geometry table = made(kTable);
    // Tablero estrecho y grueso, y patas gordas y metidas hacia dentro.
    const std::string sketch = "# mesa\ncaja 0 0.64 0 0.9 0.1 0.5 madera\n"
                               "caja -0.35 0 0.18 0.1 0.64 0.1 madera\ncaja 0.35 0 0.18 0.1 0.64 0.1 madera\n"
                               "caja -0.35 0 -0.18 0.1 0.64 0.1 madera\ncaja 0.35 0 -0.18 0.1 0.64 0.1 madera";
    const std::vector<likeness::Target> targets{{photo(table, View::Front), View::Front}, {photo(table, View::Right), View::Right}};
    const auto r = likeness::fit(sketch, targets, {.seconds = 20});
    CAPTURE(r.parts, r.before, r.tries);
    CHECK(r.before < 0.7);
    CHECK(r.after > 0.93);
    CHECK_FALSE(r.changes.empty());
    const Geometry fitted = made(r.parts);
    CHECK(fitted.bounds().size().x() == Approx(1.2).epsilon(0.03));
    CHECK(fitted.bounds().size().z() == Approx(0.7).epsilon(0.04));
    // Las formas, los materiales, los comentarios y los ceros no se tocan; lo simétrico lo sigue siendo.
    CHECK_THAT(r.parts, ContainsSubstring("# mesa\ncaja 0 0.") && ContainsSubstring("madera"));
    CHECK(fitted.bounds().min.x() == Approx(-fitted.bounds().max.x()).margin(1e-3));
    CHECK(connectedPieces(fitted).count == connectedPieces(table).count);

    CHECK_THROWS_WITH(likeness::fit("caja 0 0 0 1", targets), ContainsSubstring("Renglón 1"));
    CHECK_THROWS_WITH(likeness::fit(sketch, {}), ContainsSubstring("Falta la imagen"));
    std::stop_source stop;
    stop.request_stop();
    CHECK(likeness::fit(sketch, targets, {}, stop.get_token()).parts == sketch);
}
