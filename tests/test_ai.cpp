// Modelos de IA: el motor de cálculo y los nodos que lo usan.
#include "ai/net.h"
#include "cook_helpers.h"

#include "ff/ai.h"

#include <Eigen/Core>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <tbb/global_control.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

using namespace ff;
using namespace fftest;
using Catch::Approx;

namespace {

std::string model(const std::string& steps, const std::vector<float>& weights) {
    std::string out = "FFIA 1\n" + steps + "weights " + std::to_string(weights.size() * 2) + "\n";
    for (float w : weights) {
        const Eigen::half h(w);
        out.append(reinterpret_cast<const char*>(&h), 2);
    }
    return out;
}

Picture prepared;
void source() {
    static const bool once = [] {
        Registry::extend({.id = "test_ai_picture", .label = "Prueba", .category = "Prueba", .description = "Para las pruebas.",
                          .inputs = {}, .params = {ParamSpec::integer("version", "Versión", 0, 0, 9)},
                          .cook = [](CookContext&) {
                              Geometry g;
                              g.picture = std::make_shared<Picture>(prepared);
                              return g;
                          }});
        return true;
    }();
    (void)once;
}

Picture through(const char* type, Picture in, std::vector<std::pair<std::string, ParamValue>> values = {}) {
    source();
    prepared = std::move(in);
    Bench bench;
    return *bench.geometry(bench.add(type, std::move(values), {bench.add("test_ai_picture")})).picture;
}

/// Una pelota roja con sombra sobre un fondo de cielo y suelo.
Picture ball(int w, int h) {
    Picture p(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float u = (float(x) - 0.5f * float(w)) / float(h), v = (float(y) - 0.5f * float(h)) / float(h), r = std::sqrt(u * u + v * v) / 0.28f;
            Vec3 c = v < 0.2f ? Vec3(0.35f, 0.5f, 0.7f) : Vec3(0.3f, 0.32f, 0.28f);
            if (r < 1) c = Vec3(0.8f, 0.05f, 0.04f) * (0.25f + 0.75f * std::max(0.f, (-u - v) / 0.28f * 0.6f + std::sqrt(1 - r * r) * 0.6f));
            p.at(x, y) = Vec4(c.x(), c.y(), c.z(), 1);
        }
    return p;
}

}  // namespace

TEST_CASE("IA: cada operación da lo que se calcula a mano", "[ai]") {
    ai::Tensor in(1, 2, 3);
    in.values = {1, 2, 3, 4, 5, 6};
    SECTION("filtro, con ceros alrededor") {
        // Suma del punto y su vecino de la derecha, más uno.
        const ai::Net net(model("input a 1\nconv b a 1 3 1 1 0 16\noutput c b\n", {0, 0, 0, 0, 1, 1, 0, 0, 0, 1}));
        CHECK(net.run(in).values == std::vector<float>{4, 6, 4, 10, 12, 7});
    }
    SECTION("filtro con huecos") {
        const ai::Net net(model("input a 1\nconv b a 1 3 2 1 0 16\noutput c b\n", {0, 0, 0, 0, 0, 1, 0, 0, 0, 0}));
        CHECK(net.run(in).values == std::vector<float>{3, 0, 0, 6, 0, 0});
    }
    SECTION("filtro que reduce a la mitad, uno por canal") {
        ai::Tensor two(2, 2, 4);
        two.values = {1, 2, 3, 4, 5, 6, 7, 8, 1, 1, 1, 1, 1, 1, 1, 1};
        // El primero deja el punto de arriba a la izquierda; el segundo suma los nueve, y fuera hay ceros.
        std::vector<float> w(20, 1.f);
        std::fill(w.begin() + 1, w.begin() + 9, 0.f);
        w[18] = 0, w[19] = 10;
        const ai::Net net(model("input a 2\nconv b a 2 3 1 2 1 16\noutput c b\n", w));
        CHECK(net.run(two).values == std::vector<float>{1, 3, 16, 14});
    }
    SECTION("pesos en 8 bits") {
        std::string file = "FFIA 1\ninput a 1\nconv b a 1 1 1 1 0 8\noutput c b\nweights 5\n";
        const Eigen::half scale(0.5f);
        file.append(reinterpret_cast<const char*>(&scale), 2);
        file += char(-3);
        file.append(2, '\0');
        CHECK(ai::Net(file).run(in).values == std::vector<float>{-1.5f, -3, -4.5f, -6, -7.5f, -9});
    }
    SECTION("reducir, ampliar y juntar") {
        const ai::Net net(model("input a 1\nhalve b a\nlike c b a\njoin d a c\noutput e d\n", {}));
        const auto out = net.run(in);
        CHECK(out.channels == 2);
        CHECK(out.values == std::vector<float>{1, 2, 3, 4, 5, 6, 5, 5.5f, 6, 5, 5.5f, 6});
    }
    SECTION("repartir canales en puntos") {
        const ai::Net net(model("input a 4\nshuffle b a 2\nrepeat c b 2\nadd d c c\noutput e d\n", {}));
        ai::Tensor four(4, 1, 1);
        four.values = {1, 2, 3, 4};
        CHECK(net.run(four).values == std::vector<float>{2, 2, 4, 4, 2, 2, 4, 4, 6, 6, 8, 8, 6, 6, 8, 8});
    }
    SECTION("cortar los negativos") {
        in.values[1] = -2;
        CHECK(ai::Net(model("input a 1\nrelu b a\noutput c b\n", {})).run(in).values[1] == 0);
        CHECK(ai::Net(model("input a 1\nprelu b a\noutput c b\n", {0.5f})).run(in).values[1] == -1);
        CHECK(ai::Net(model("input a 1\nsigmoid b a\noutput c b\n", {})).run(in).values[0] == Approx(0.731059f));
    }
}

TEST_CASE("IA: un modelo dañado se rechaza con un mensaje", "[ai]") {
    const std::string good = model("input a 1\nconv b a 1 3 1 1 0 16\noutput c b\n", std::vector<float>(10, 1.f));
    CHECK_NOTHROW(ai::Net(good));
    for (size_t n = 0; n < good.size(); ++n) CHECK_THROWS_AS(ai::Net(good.substr(0, n)), std::runtime_error);
    for (const char* steps : {"conv b a 1 3 1 1 0 16\n", "input a 1\nconv b x 1 3 1 1 0 16\noutput c b\n", "input a 1\nconv b a 4096 15 1 1 0 16\noutput c b\n",
                              "input a 1\nconv b a 1 2 1 1 0 16\noutput c b\n", "input a 0\noutput c a\n", "input a 1\nnada b a\noutput c b\n", "input a 1\n",
                              "input a 3\nshuffle b a 2\noutput c b\n"})
        CHECK_THROWS_AS(ai::Net(model(steps, {})), std::runtime_error);
    const ai::Net net(good);
    CHECK_THROWS_AS(net.run(ai::Tensor(2, 4, 4)), std::runtime_error);
    CHECK_THROWS_AS(ai::Net::shared("no-existe"), std::runtime_error);
}

TEST_CASE("Quitar fondo: separa la pelota de lo que la rodea", "[ai]") {
    const Picture in = ball(480, 270);
    const Picture cut = through("image_cutout", in);
    REQUIRE(cut.width == 480);
    CHECK(cut.at(240, 135).w() > 0.95f);
    CHECK(cut.at(210, 100).w() > 0.95f);
    for (const auto& [x, y] : {std::pair{20, 20}, {460, 20}, {20, 250}, {460, 250}, {90, 135}}) CHECK(cut.at(x, y).w() < 0.05f);
    CHECK(cut.at(240, 135).x() == Approx(in.at(240, 135).x() * cut.at(240, 135).w()));

    const Picture mask = through("image_cutout", in, {{"result", std::string("mask")}, {"invert", true}});
    CHECK(mask.at(240, 135).x() < 0.05f);
    CHECK(mask.at(20, 20).x() > 0.95f);
    CHECK(mask.at(20, 20).w() == 1);
    CHECK_FALSE(through("image_cutout", ball(1, 1)).color.empty());
}

TEST_CASE("Ampliar: el tamaño, el color y la opacidad son los de la imagen", "[ai]") {
    Picture in = ball(150, 90);
    in.depth.assign(in.color.size(), 2.f);
    for (int y = 0; y < 90; ++y)
        for (int x = 0; x < 30; ++x) in.at(x, y) *= 0.5f;  // medio transparente
    for (int y = 60; y < 90; ++y)
        for (int x = 100; x < 150; ++x) in.at(x, y) = Vec4(6, 3, 1.5f, 1);  // una luz más fuerte que el blanco
    for (int times : {2, 4}) {
        const Picture out = through("image_upscale", in, {{"times", std::to_string(times)}});
        REQUIRE(out.width == 150 * times);
        REQUIRE(out.height == 90 * times);
        CHECK(out.depth.size() == out.color.size());
        // Cuánto se aparta, de media, el cuadro que sale de cada punto.
        const auto error = [&](int x, int y) {
            Vec4 mean = Vec4::Zero();
            for (int j = 0; j < times; ++j)
                for (int i = 0; i < times; ++i) mean += out.at(x * times + i, y * times + j) / float(times * times);
            return (mean - in.at(x, y)).cwiseAbs().maxCoeff() / std::max(1.f, in.at(x, y).maxCoeff());
        };
        CHECK(error(75, 40) < 0.04f);
        CHECK(error(50, 10) < 0.04f);
        CHECK(error(12, 12) < 0.04f);
        CHECK(error(128, 75) < 0.04f);
        CHECK(out.at(12 * times, 12 * times).w() == Approx(0.5f));
    }
}

TEST_CASE("Ampliar: no se notan las juntas ni cambia con el número de hilos", "[ai]") {
    // La misma zona, calculada en medio de un trozo y en la junta entre dos.
    Picture wide = ball(200, 60), part(100, 60);
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 100; ++x) part.at(x, y) = wide.at(x + 78, y);
    const Picture whole = through("image_upscale", wide), alone = through("image_upscale", part);
    float worst = 0;
    for (int y = 0; y < 120; ++y)
        for (int x = 40; x < 160; ++x) worst = std::max(worst, (whole.at(x + 156, y) - alone.at(x, y)).cwiseAbs().maxCoeff());
    CHECK(worst < 1e-4f);
    const tbb::global_control one(tbb::global_control::max_allowed_parallelism, 1);
    const Picture again = through("image_upscale", wide);
    CHECK(std::memcmp(again.color.data(), whole.color.data(), whole.color.size() * sizeof(Vec4)) == 0);
}

TEST_CASE("Profundidad: la pelota está delante del fondo, entre las distancias pedidas", "[ai]") {
    const Picture in = ball(480, 270);
    const Picture out = through("image_depth", in, {{"from", 2.0}, {"to", 10.0}});
    REQUIRE(out.depth.size() == in.color.size());
    CHECK(out.color == in.color);
    CHECK(out.depth[out.index(240, 135)] < 0.7f * out.depth[out.index(30, 60)]);
    const auto [low, high] = std::minmax_element(out.depth.begin(), out.depth.end());
    CHECK(*low >= 1.99f);
    CHECK(*high <= 10.01f);
    CHECK(*low < 2.3f);
    CHECK(*high > 7);
    const Picture map = through("image_depth", in, {{"result", std::string("map")}});
    CHECK(map.at(240, 135).x() > map.at(30, 60).x() + 0.2f);
    CHECK_FALSE(through("image_depth", ball(1, 1)).depth.empty());
}

TEST_CASE("Relieve: cada punto queda a su distancia y los saltos se cortan", "[ai]") {
    source();
    Picture in(100, 50);
    in.depth.assign(in.color.size(), 4.f);
    for (int y = 0; y < 50; ++y)
        for (int x = 0; x < 100; ++x) {
            in.at(x, y) = Vec4(1, 0.2f, 0, 1);
            if (x < 50) in.depth[in.index(x, y)] = 2;
        }
    in.depth[in.index(75, 25)] = std::numeric_limits<float>::infinity();  // cielo
    prepared = in;
    Bench bench;
    const NodeId photo = bench.add("test_ai_picture"), node = bench.add("image_relief", {{"columns", 100}, {"fov", 90.0}, {"tear", 0.1}}, {photo});
    const Geometry g = bench.geometry(node);
    // Dos rejillas de 50 × 50 puntos, menos las cuatro caras de alrededor del cielo.
    CHECK(g.primCount() == 2 * 49 * 49 - 4);
    CHECK(g.pointCount() == 100 * 50 - 1);
    const Bounds b = g.bounds();
    CHECK(b.max.z() - b.min.z() == Approx(2));
    CHECK(b.min.x() == Approx(-2 * 0.99f));  // con 90 grados, a 2 m se ven 2 m a cada lado
    CHECK(b.max.x() == Approx(4 * 0.99f));
    const auto& p = g.positions();
    const auto face = g.prim(0);
    CHECK((p[size_t(face[1])] - p[size_t(face[0])]).cross(p[size_t(face[2])] - p[size_t(face[0])]).z() > 0);  // mira a la cámara
    CHECK(g.points.find<Vec3>(attr::paint)->front().x() == Approx(1));

    bench.graph.setParam(node, "tear", 1000.0);
    CHECK(bench.geometry(node).primCount() == 99 * 49 - 4);
    prepared.depth.clear();
    const NodeId flat = bench.add("test_ai_picture", {{"version", 1}});
    CHECK(bench.error(bench.add("image_relief", {}, {flat})).find("Profundidad") != std::string::npos);
}

TEST_CASE("Limpiar el grano: se acerca a la imagen sin él y conserva los bordes", "[ai]") {
    // Más grande que un trozo, para pasar también por las juntas.
    RenderLayers layers{900, 64, {}, {}, {}};
    std::vector<Vec3> truth;
    uint32_t seed = 1;
    const auto random = [&] { return float((seed = seed * 1664525u + 1013904223u) >> 8) / float(1 << 24); };
    for (int y = 0; y < layers.height; ++y)
        for (int x = 0; x < layers.width; ++x) {
            const Vec3 albedo = x / 45 % 2 ? Vec3(0.7f, 0.2f, 0.1f) : Vec3(0.2f, 0.3f, 0.6f);
            truth.emplace_back(albedo * (0.5f + 3.f * float(x) / 900));
            layers.albedo.push_back(albedo);
            layers.normal.emplace_back(0, 0, 1);
            layers.color.emplace_back(truth.back() * (-std::log(1 - random() * 0.9999f)));  // grano como el de pocas muestras
        }
    const auto error = [&](const std::vector<Vec3>& a) {
        double sum = 0;
        for (size_t i = 0; i < a.size(); ++i) sum += double((a[i] - truth[i]).squaredNorm());
        return std::sqrt(sum / double(a.size()));
    };
    const std::vector<Vec3> clean = cleanRender(layers);
    CHECK(error(clean) < 0.15 * error(layers.color));
    {
        // Con un alto que no es múltiplo del bloque de la red, el último renglón sale tan limpio como los demás.
        RenderLayers cut = layers;
        cut.height = 52;
        const size_t n = 900 * 52;
        cut.color.resize(n), cut.albedo.resize(n), cut.normal.resize(n);
        const std::vector<Vec3> edge = cleanRender(cut);
        const auto row = [&](size_t y) {
            double sum = 0;
            for (size_t x = 0; x < 900; ++x) sum += double((edge[y * 900 + x] - truth[y * 900 + x]).squaredNorm());
            return std::sqrt(sum / 900);
        };
        CHECK(row(51) < 2 * row(26));
    }

    // Una escena mil veces más oscura sale igual de limpia, y un valor imposible no la estropea.
    RenderLayers dark = layers;
    for (Vec3& c : dark.color) c /= 1024;
    dark.color[5000] = Vec3::Constant(std::numeric_limits<float>::quiet_NaN());
    std::vector<Vec3> bright = cleanRender(dark);
    for (Vec3& c : bright) c *= 1024;
    CHECK(error(bright) < 0.16 * error(layers.color));

    for (Vec3& c : dark.color) c.setZero();
    float most = 0;
    for (const Vec3& c : cleanRender(dark)) most = std::max(most, c.maxCoeff());
    CHECK(most < 0.01f);
    layers.normal.pop_back();
    CHECK_THROWS_AS(cleanRender(layers), std::runtime_error);
    std::stop_source stop;
    stop.request_stop();
    CHECK_THROWS_AS(cleanRender(dark, stop.get_token()), std::runtime_error);
}
