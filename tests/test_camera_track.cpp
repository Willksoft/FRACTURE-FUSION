#include "cook_helpers.h"

#include "camera_solve.h"
#include "ff/files.h"
#include "ff/look.h"
#include "ff/picture.h"
#include "parallel.h"
#include "random.h"
#include "video.h"

#include <Eigen/LU>
#include <Eigen/SVD>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <numeric>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

/// Cámara conocida, escrita como en los ajustes de la escena.
struct View {
    Vec3d eye, target;
    double roll = 0;  // en grados
};

/// Derecha, arriba y frente: la misma cuenta que path_tracer.cpp.
struct Axes {
    Vec3d right, up, forward;
    explicit Axes(const View& v) : forward((v.target - v.eye).normalized()) {
        right = forward.cross(Vec3d::UnitY()).normalized();
        up = right.cross(forward);
        const double a = v.roll * kPi / 180;
        const Vec3d side = right * std::cos(a) - up * std::sin(a);
        up = right * std::sin(a) + up * std::cos(a);
        right = side;
    }
};

using Path = std::function<View(double)>;  ///< De 0, al principio de la toma, a 1.

/// En qué píxel se ve un punto, o nada si queda detrás.
std::optional<Vec2d> seen(const View& v, double fov, double width, double height, const Vec3d& p) {
    const Axes a(v);
    const Vec3d d = p - v.eye;
    const double depth = d.dot(a.forward), scale = std::tan(fov * kPi / 360) * depth;
    if (depth <= 0.05) return std::nullopt;
    return Vec2d((d.dot(a.right) / scale * height + width) / 2, (1 - d.dot(a.up) / scale) * height / 2);
}

double normal(Random& r) { return std::sqrt(-2 * std::log(1 - r.unit())) * std::cos(2 * kPi * r.unit()); }

struct Scene {
    int frames = 40;
    double fov = 35, noise = 0.2;
    double loose = 0.1;  ///< Parte de los puntos que se mueve por su cuenta.
    Path path;
    std::function<Vec3d(Random&)> point = [](Random& r) { return Vec3d(r.unit() * 8 - 4, r.unit() * 4 - 1, r.unit() * 8 - 4); };
    int points = 400;
};

constexpr double kWidth = 960, kHeight = 540;

std::vector<Track> project(const Scene& s) {
    std::vector<Track> tracks;
    Random r(5);
    for (int k = 0; k < s.points; ++k) {
        const Vec3d p = s.point(r);
        const Vec3d speed = r.unit() < s.loose ? Vec3d(Vec3d(normal(r), normal(r), normal(r)) * 0.03) : Vec3d(Vec3d::Zero());
        const int first = int(r.unit() * s.frames) - 20;
        Track t;
        for (int f = std::max(first, 0); f < std::min(first + 50, s.frames); ++f) {
            const auto at = seen(s.path(double(f) / (s.frames - 1)), s.fov, kWidth, kHeight, p + speed * (f - first));
            const bool inside = at && at->x() > 0 && at->y() > 0 && at->x() < kWidth && at->y() < kHeight;
            if (!inside && !t.places.empty()) break;
            if (!inside) continue;
            if (t.places.empty()) t.first = f;
            t.places.push_back((*at + Vec2d(normal(r), normal(r)) * s.noise).cast<float>());
        }
        if (t.places.size() >= 3) tracks.push_back(std::move(t));
    }
    return tracks;
}

/// Diferencia con la cámara real tras igualar giro, tamaño y posición: lugar, en
/// partes del recorrido, y giro, en grados.
struct Off {
    double place = 0, turn = 0;
};
Off compare(const std::vector<Vec3d>& centers, const std::vector<Eigen::Matrix3d>& axes, const std::vector<View>& real) {
    Eigen::Matrix3d mix = Eigen::Matrix3d::Zero();
    std::vector<Eigen::Matrix3d> wanted;
    for (size_t i = 0; i < real.size(); ++i) {
        const Axes a(real[i]);
        Eigen::Matrix3d m;
        m.row(0) = a.right.transpose(), m.row(1) = -a.up.transpose(), m.row(2) = a.forward.transpose();
        wanted.push_back(m);
        mix += m.transpose() * axes[i];
    }
    const Eigen::JacobiSVD<Eigen::Matrix3d> svd(mix, Eigen::ComputeFullU | Eigen::ComputeFullV);
    const Eigen::Matrix3d turn = svd.matrixU() * svd.matrixV().transpose();
    Vec3d a = Vec3d::Zero(), b = Vec3d::Zero();
    for (size_t i = 0; i < real.size(); ++i) a += real[i].eye / double(real.size()), b += turn * centers[i] / double(real.size());
    double both = 0, square = 0, way = 0, off = 0;
    for (size_t i = 0; i < real.size(); ++i) {
        const Vec3d p = real[i].eye - a, q = turn * centers[i] - b;
        both += p.dot(q), square += q.squaredNorm(), way += p.squaredNorm();
    }
    Off out;
    for (size_t i = 0; i < real.size(); ++i) {
        off += (real[i].eye - a - (turn * centers[i] - b) * (both / square)).squaredNorm();
        out.turn = std::max(out.turn, Eigen::AngleAxisd(Eigen::Matrix3d(wanted[i] * turn * axes[i].transpose())).angle() * 180 / kPi);
    }
    out.place = way > 0 ? std::sqrt(off / way) : 0;
    return out;
}

Off compare(const CameraSolution& s, const Scene& scene) {
    std::vector<Vec3d> centers;
    std::vector<Eigen::Matrix3d> axes;
    std::vector<View> real;
    for (int f = 0; f < scene.frames; ++f) {
        if (!s.cameras[size_t(f)].solved) continue;
        centers.push_back(s.cameras[size_t(f)].center), axes.push_back(s.cameras[size_t(f)].rotation);
        real.push_back(scene.path(double(f) / (scene.frames - 1)));
    }
    return compare(centers, axes, real);
}

int solvedCount(const CameraSolution& s) {
    return int(std::count_if(s.cameras.begin(), s.cameras.end(), [](const SolvedCamera& c) { return c.solved; }));
}

CameraSolution solve(const Scene& s, double fov = 0) { return solveCamera(project(s), s.frames, kWidth, kHeight, fov > 0 ? focalOfFov(fov, kHeight) : 0); }

View orbit(double t) { return {Vec3d(9 * std::sin(t * 0.8), 3 + t, 9 * std::cos(t * 0.8)), Vec3d(0, 1, 0), 6 * std::sin(3 * t)}; }

// ------------------------------------------------- Vídeo de un sitio inventado

double grain(int x, int y, int z) { return Random(77, uint64_t(uint32_t(x)) << 42 ^ uint64_t(uint32_t(y)) << 21 ^ uint32_t(z)).unit(); }

/// Manchas de varios tamaños, distintas en cada lugar del espacio.
double pattern(const Vec3d& p) {
    double sum = 0, share = 0.5;
    for (double size : {0.9, 0.35, 0.14}) {
        const Vec3d q = p / size;
        const int x = int(std::floor(q.x())), y = int(std::floor(q.y())), z = int(std::floor(q.z()));
        const auto ease = [](double t) { return t * t * (3 - 2 * t); };
        const double u = ease(q.x() - x), v = ease(q.y() - y), w = ease(q.z() - z);
        double value = 0;
        for (int k = 0; k < 8; ++k) value += grain(x + (k & 1), y + (k >> 1 & 1), z + (k >> 2)) * (k & 1 ? u : 1 - u) * (k & 2 ? v : 1 - v) * (k & 4 ? w : 1 - w);
        sum += value * share, share *= 0.7;
    }
    return std::clamp((sum / 1.095 - 0.5) * 2 + 0.5, 0., 1.);
}

struct Block {
    Vec3d low, high;
};
const std::vector<Block> kBlocks{{Vec3d(-1, 0, -1), Vec3d(1, 1.6, 1)}, {Vec3d(1.8, 0, -3), Vec3d(3, 3, -1.8)}, {Vec3d(-3.4, 0, -2.6), Vec3d(-2, 1, -0.6)}, {Vec3d(-9, 0, -8), Vec3d(9, 5, -7)}};

/// Distancia a la que la mirada toca algo, o infinito.
double hit(const Vec3d& eye, const Vec3d& d) {
    double best = d.y() < 0 ? -eye.y() / d.y() : std::numeric_limits<double>::infinity();
    for (const Block& b : kBlocks) {
        double in = 0, out = best;
        for (int k = 0; k < 3; ++k) {
            const double s = (b.low[k] - eye[k]) / d[k], t = (b.high[k] - eye[k]) / d[k];
            in = std::max(in, std::min(s, t)), out = std::min(out, std::max(s, t));
        }
        if (in > 0 && in < out) best = in;
    }
    return best;
}

Image photo(const View& v, double fov, int width, int height) {
    Image out{width, height, std::vector<uint8_t>(size_t(width) * size_t(height) * 4, 255)};
    const Axes a(v);
    const double scale = std::tan(fov * kPi / 360);
    parallelFor(size_t(height), 4, [&](size_t y) {
        for (int x = 0; x < width; ++x) {
            double sum = 0;
            // Cuatro miradas por píxel, como hace el render, para que los bordes no salten.
            for (int k = 0; k < 4; ++k) {
                const double px = x + 0.25 + 0.5 * (k & 1), py = double(y) + 0.25 + 0.5 * (k >> 1);
                const Vec3d d = a.forward + (a.right * ((2 * px - width) / height) + a.up * (1 - 2 * py / height)) * scale;
                const double t = hit(v.eye, d);
                sum += t < 60 ? pattern(v.eye + d * t) : 0.8;
            }
            const double value = sum / 4;
            uint8_t* p = &out.rgba[4 * (y * size_t(width) + size_t(x))];
            p[0] = uint8_t(40 + 200 * value), p[1] = uint8_t(30 + 180 * value), p[2] = uint8_t(60 + 120 * value);
        }
    });
    return out;
}

void film(const std::filesystem::path& to, const Path& path, int frames, double fov, int width, int height) {
    VideoWriter video(to, width, height, 24);
    for (int f = 0; f < frames; ++f) video.add(photo(path(double(f) / (frames - 1)), fov, width, height));
    video.finish();
}

Geometry at(Bench& b, NodeId id, int frame) {
    const auto r = b.cooker.cook(b.graph, id, {}, {}, frame);
    if (!r.geometry) throw std::runtime_error(r.reports.at(id).message);
    return *r.geometry;
}

View viewOf(const SceneSettings& s) { return {s.camera.cast<double>(), s.target.cast<double>(), double(s.roll)}; }

}  // namespace

TEST_CASE("cámara 3D: recupera un recorrido con ruido y puntos que se mueven solos", "[camera]") {
    for (const double fov : {20., 35., 60.}) {
        Scene s{.fov = fov, .path = orbit};
        const CameraSolution r = solve(s);
        INFO("campo de visión " << fov << ", " << r.problem);
        CHECK(solvedCount(r) == s.frames);
        CHECK(fovOfFocal(r.focal, kHeight) == Approx(fov).epsilon(0.01));
        CHECK(r.error < 0.3);
        CHECK_FALSE(r.focalUnsure);
        const Off off = compare(r, s);
        CHECK(off.place < 0.005);
        CHECK(off.turn < 0.1);
    }
    // Con casi la mitad de los puntos a su aire.
    Scene hard{.noise = 0.3, .loose = 0.4, .path = orbit};
    const CameraSolution r = solve(hard);
    CHECK(solvedCount(r) == hard.frames);
    CHECK(compare(r, hard).place < 0.01);
}

TEST_CASE("cámara 3D: sirve una escena plana y una toma muy corta", "[camera]") {
    Scene plane{.path = orbit, .point = [](Random& r) { return Vec3d(r.unit() * 12 - 6, 0, r.unit() * 12 - 6); }};
    CameraSolution r = solve(plane);
    CHECK(solvedCount(r) == plane.frames);
    CHECK(compare(r, plane).place < 0.01);
    CHECK(fovOfFocal(r.focal, kHeight) == Approx(35).epsilon(0.03));
    // El suelo queda sobre Y=0 y la cámara por encima, a la distancia pedida.
    CHECK(placeSolution(r, 7, true));
    double off = 0, away = 0;
    for (const SolvedPoint& p : r.points) off += std::abs(p.position.y()) / double(r.points.size());
    for (const SolvedPoint& p : r.points) away += (p.position - r.cameras[0].center).norm() / double(r.points.size());
    CHECK(off < 0.02);
    CHECK(away == Approx(7).epsilon(0.1));
    CHECK(r.cameras[0].center.y() > 1);
    CHECK(r.cameras[0].forward().z() < 0);
    CHECK(std::abs(r.cameras[0].forward().x()) < 1e-9);

    Scene brief{.frames = 4, .noise = 0.1, .path = [](double t) { return orbit(t * 0.2); }};
    r = solve(brief, 35);
    CHECK(solvedCount(r) == 4);
    CHECK(compare(r, brief).place < 0.01);
}

TEST_CASE("cámara 3D: si solo gira, resuelve el giro y lo dice", "[camera]") {
    Scene s{.path = [](double t) { return View{Vec3d::Zero(), Vec3d(std::sin(t * 1.5), 0.2 * std::sin(4 * t), std::cos(t * 1.5)), 0}; },
            .point = [](Random& r) { return Vec3d(Vec3d(normal(r), normal(r), normal(r)).normalized() * (5 + 20 * r.unit())); },
            .points = 2500};
    CameraSolution r = solve(s);
    CHECK(r.onlyTurns);
    CHECK(solvedCount(r) == s.frames);
    CHECK(fovOfFocal(r.focal, kHeight) == Approx(35).epsilon(0.01));
    CHECK(compare(r, s).turn < 0.1);
    CHECK_FALSE(placeSolution(r, 3, true));
    CHECK(r.points[0].position.norm() == Approx(3).epsilon(0.01));
    // Queda de pie aunque de media mire un poco hacia arriba.
    for (int f = 0; f < s.frames; f += 13) CHECK(r.cameras[size_t(f)].forward().y() == Approx(Axes(s.path(double(f) / (s.frames - 1))).forward.y()).margin(0.01));
}

TEST_CASE("cámara 3D: explica lo que no puede resolver", "[camera]") {
    // Un desplazamiento sin giros vale para cualquier focal.
    Scene slide{.path = [](double t) { return View{Vec3d(3 * t, 2, 9), Vec3d(3 * t, 1, 0)}; }};
    CameraSolution r = solve(slide);
    CHECK(r.problem.empty());
    CHECK(r.focalUnsure);
    r = solve(slide, 35);
    CHECK_FALSE(r.focalUnsure);
    CHECK(compare(r, slide).place < 0.01);

    CHECK_THAT(solve({.path = [](double) { return orbit(0); }}).problem, ContainsSubstring("no se mueve"));
    CHECK_THAT(solve({.frames = 2, .path = orbit}).problem, ContainsSubstring("corta"));
    CHECK_THAT(solve({.loose = 1, .path = orbit}).problem, ContainsSubstring("por su cuenta"));
    CHECK_THAT(solve({.path = orbit, .points = 3}).problem, ContainsSubstring("poco detalle"));
    CHECK_FALSE(solveCamera({}, 20, kWidth, kHeight, 0).problem.empty());
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(solveCamera(project({.path = orbit}), 40, kWidth, kHeight, 0, stop.get_token()).problem.empty());
}

TEST_CASE("cámara 3D: de un vídeo a la escena, cada punto cae donde se ve", "[camera]") {
    const TempDir dir;
    const auto file = dir.path / "toma.avi";
    constexpr int kFrames = 30, kW = 480, kH = 270;
    const Path path = [](double t) { return View{Vec3d(7 * std::sin(t * 0.7 - 0.3), 2.6 + 0.6 * t, 7 * std::cos(t * 0.7 - 0.3)), Vec3d(0, 0.8, -0.5), 5 * t}; };
    film(file, path, kFrames, 40, kW, kH);
    Bench b;
    const NodeId id = b.add("camera_track", {{"path", toUtf8(file)}, {"count", 250}, {"distance", 7.0}});

    std::vector<Vec3d> centers;
    std::vector<Eigen::Matrix3d> axes;
    std::vector<View> real;
    double off = 0;
    size_t count = 0, points = 0;
    for (int f = 1; f <= kFrames; ++f) {
        const Geometry g = at(b, id, f);
        const SceneSettings s = SceneSettings::of(g);
        REQUIRE(s.hasCamera);
        CHECK(double(s.fov) == Approx(40).epsilon(0.02));
        const View v = viewOf(s);
        const Axes a(v);
        Eigen::Matrix3d m;
        m.row(0) = a.right.transpose(), m.row(1) = -a.up.transpose(), m.row(2) = a.forward.transpose();
        centers.push_back(v.eye), axes.push_back(m), real.push_back(path(double(f - 1) / (kFrames - 1)));
        points = g.pointCount();
        CHECK(g.points.find<Vec3>(attr::color));
        CHECK(g.points.find<float>(attr::size));
    }
    CHECK(points > 200);
    const Off camera = compare(centers, axes, real);
    CHECK(camera.place < 0.01);
    CHECK(camera.turn < 0.2);

    // Prueba independiente: un punto recuperado se lleva a la imagen del principio, se
    // mira qué hay ahí en la escena real, y ese lugar tiene que verse en el mismo sitio
    // que el punto recuperado en los demás fotogramas.
    const std::vector<Vec3> cloud = at(b, id, 1).positions();
    std::vector<double> errors;
    for (const Vec3& p : cloud) {
        const auto start = seen(viewOf(SceneSettings::of(at(b, id, 1))), double(SceneSettings::of(at(b, id, 1)).fov), kW, kH, p.cast<double>());
        if (!start || start->x() < 5 || start->y() < 5 || start->x() > kW - 5 || start->y() > kH - 5) continue;
        const Axes a(real[0]);
        const Vec3d d = a.forward + (a.right * ((2 * start->x() - kW) / kH) + a.up * (1 - 2 * start->y() / kH)) * std::tan(40 * kPi / 360);
        const double t = hit(real[0].eye, d);
        if (t > 60) continue;
        const Vec3d truth = real[0].eye + d * t;
        for (const int f : {10, 20, 30}) {
            const SceneSettings s = SceneSettings::of(at(b, id, f));
            const auto mine = seen(viewOf(s), double(s.fov), kW, kH, p.cast<double>()), theirs = seen(real[size_t(f - 1)], 40, kW, kH, truth);
            // Los que ahora se ven detrás de otra cosa no se comparan.
            if (!mine || !theirs || std::abs(hit(real[size_t(f - 1)].eye, truth - real[size_t(f - 1)].eye) - 1) > 0.01) continue;
            errors.push_back((*mine - *theirs).norm());
            off += errors.back(), ++count;
        }
    }
    REQUIRE(count > 150);
    std::nth_element(errors.begin(), errors.begin() + std::ptrdiff_t(errors.size() / 2), errors.end());
    CHECK(errors[errors.size() / 2] < 0.5);
    CHECK(double(std::count_if(errors.begin(), errors.end(), [](double e) { return e < 2; })) > 0.85 * double(errors.size()));

    // La escena queda de pie, a la distancia pedida, y «Escena» acepta la cámara.
    size_t floor = 0;
    for (const Vec3& p : cloud) floor += std::abs(p.y()) < 0.08f;
    CHECK(floor > cloud.size() / 5);
    const Axes upright(real[0]), mine(viewOf(SceneSettings::of(at(b, id, 1))));
    CHECK(mine.forward.y() == Approx(upright.forward.y()).margin(0.01));
    CHECK(mine.right.y() == Approx(upright.right.y()).margin(0.01));
    const NodeId scene = b.add("scene", {}, {b.add("box"), id});
    const SceneSettings joined = SceneSettings::of(at(b, scene, 12)), alone = SceneSettings::of(at(b, id, 12));
    CHECK(joined.hasCamera);
    CHECK(joined.camera == alone.camera);
    CHECK(joined.target == alone.target);
    CHECK(joined.fov == alone.fov);
    CHECK(joined.roll == alone.roll);

    // Cambiar el tamaño o la posición no repite el cálculo.
    b.graph.setParam(id, "distance", 14.0);
    b.graph.setParam(id, "move", Vec3(1, 2, 3));
    const auto begin = std::chrono::steady_clock::now();
    const Geometry moved = at(b, id, 1);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() < 0.1);
    CHECK((moved.positions()[0] - (cloud[0] * 2 + Vec3(1, 2, 3))).norm() < 1e-3f);
    CHECK(b.cooker.cook(b.graph, id, {}, {}, 31).reports.at(id).message.find("se queda quieta") != std::string::npos);
}

TEST_CASE("cámara 3D: secuencias numeradas, errores e interrupciones", "[camera]") {
    const TempDir dir;
    const Path path = [](double t) { return View{Vec3d(3 * t - 1.5, 2.5, 7), Vec3d(0, 0.8, 0)}; };
    for (int f = 0; f < 8; ++f) savePng(photo(path(f / 7.), 45, 240, 160), dir.path / ("toma_00" + std::to_string(f + 10) + ".png"));
    Bench b;
    const NodeId id = b.add("camera_track");
    CHECK_THAT(b.error(id), ContainsSubstring("Elige"));
    b.graph.setParam(id, "path", toUtf8(dir.path / "toma_0010.png"));
    CHECK_THAT(b.error(id), ContainsSubstring("toma_0001.png"));
    b.graph.setParam(id, "start", 10);
    b.graph.setParam(id, "fov", 45.0);
    CHECK(at(b, id, 8).pointCount() > 40);
    CHECK(SceneSettings::of(at(b, id, 8)).fov == Approx(45));
    b.graph.setParam(id, "end", 9);
    CHECK_THAT(b.error(id), ContainsSubstring("antes que el primero"));
    b.graph.setParam(id, "end", 11);
    CHECK_THAT(b.error(id), ContainsSubstring("corta"));
    b.graph.setParam(id, "end", 0);

    // Un color liso no da nada que seguir, y una imagen de otro tamaño no vale.
    Image flat{64, 64, std::vector<uint8_t>(64 * 64 * 4, 120)};
    for (int f = 1; f <= 4; ++f) savePng(flat, dir.path / ("lisa_" + std::to_string(f) + ".png"));
    const NodeId plain = b.add("camera_track", {{"path", toUtf8(dir.path / "lisa_1.png")}});
    CHECK_THAT(b.error(plain), ContainsSubstring("poco detalle"));
    savePng({32, 64, std::vector<uint8_t>(32 * 64 * 4, 120)}, dir.path / "lisa_3.png");
    CHECK_THAT(b.error(plain), ContainsSubstring("no mide lo mismo"));
    dir.write("lisa_3.png", "esto no es una imagen");
    CHECK_FALSE(b.error(plain).empty());

    std::stop_source stop;
    stop.request_stop();
    b.graph.setParam(id, "count", 333);
    CHECK(b.cooker.cook(b.graph, id, {}, stop.get_token(), 1).cancelled);

    // Dos ventanas pidiendo lo mismo a la vez: una calcula y la otra espera.
    b.graph.setParam(id, "count", 200);
    const auto job = [&] {
        Cooker cooker;
        const auto r = cooker.cook(b.graph, id, {}, {}, 5);
        return r.geometry ? SceneSettings::of(*r.geometry).camera : Vec3(Vec3::Zero());
    };
    auto one = std::async(std::launch::async, job), two = std::async(std::launch::async, job);
    const Vec3 first = one.get();
    CHECK(first == two.get());
    CHECK(first.norm() > 0.1f);
}
