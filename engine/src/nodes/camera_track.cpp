// Seguimiento de cámara: recupera la cámara con la que se grabó un vídeo.
#include "camera_solve.h"
#include "ffmpeg.h"
#include "ff/files.h"
#include "ff/look.h"
#include "ff/picture.h"
#include "ff/sequence.h"
#include "hash.h"
#include "nodes/nodes.h"
#include "parallel.h"
#include "video.h"

#include <tbb/task_arena.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <list>
#include <mutex>
#include <optional>

namespace ff::nodes {
namespace {

constexpr int kMaxFrames = 5000;

/// Reduce una imagen promediando; `pixel(x, y)` da su color.
template <class Pixel>
TrackFrame reduced(int width, int height, int wantedHeight, const Pixel& pixel) {
    TrackFrame out;
    out.height = std::min(height, wantedHeight);
    out.width = std::max(int(std::lround(double(width) * out.height / height)), 1);
    out.color.assign(size_t(out.width) * size_t(out.height), Vec3::Zero());
    const double sx = double(width) / out.width, sy = double(height) / out.height;
    // Suma lo que hay entre `from` y `to`, contando en parte los píxeles de los extremos.
    const auto average = [](double from, double to, int size, const auto& value) {
        Vec3 sum = Vec3::Zero();
        for (int k = int(from); k < std::min(int(std::ceil(to)), size); ++k) sum += value(k) * float(std::min(to, k + 1.) - std::max(from, double(k)));
        return Vec3(sum / float(to - from));
    };
    parallelFor(size_t(out.height), 8, [&](size_t row) {
        const double top = double(row) * sy;
        std::vector<Vec3> line(static_cast<size_t>(width));
        for (int x = 0; x < width; ++x) line[size_t(x)] = average(top, top + sy, height, [&](int y) { return Vec3(pixel(x, y)); });
        for (int x = 0; x < out.width; ++x)
            out.color[row * size_t(out.width) + size_t(x)] = average(x * sx, (x + 1) * sx, width, [&](int k) { return line[size_t(k)]; });
    });
    return out;
}

/// El vídeo o la secuencia de imágenes que se analiza. Los números empiezan en 1.
struct Footage {
    std::filesystem::path path;
    bool video = false;
    int first = 1, last = 0;

    std::filesystem::path file(int number) const { return video ? path : sequenceFile(path, number); }

    /// `size`: ancho y alto originales.
    TrackFrame read(int number, int height, std::array<int, 2>& size) const {
        const std::string kind = extensionOf(path);
        if (!video && (kind == "exr" || kind == "hdr")) {
            const Picture p = loadPicture(file(number));
            size = {p.width, p.height};
            return reduced(p.width, p.height, height, [&](int x, int y) { return Vec3(toDisplay(p.at(x, y).head<3>()).cwiseMin(1.f)); });
        }
        const Image image = video ? readVideoFrame(path, number - 1).image : loadImage(file(number));
        size = {image.width, image.height};
        return reduced(image.width, image.height, height, [&](int x, int y) {
            const uint8_t* p = image.pixel(x, y);
            return Vec3(Vec3(p[0], p[1], p[2]) / 255);
        });
    }
};

/// Lo que se ha seguido en una toma.
struct Shot {
    std::vector<Track> tracks;
    int frames = 0;
    std::array<int, 2> size{};  ///< Del vídeo.
    double width = 0, height = 0;  ///< De las imágenes analizadas; el ancho puede no ser entero.
};

struct Placed {
    CameraSolution solution;  ///< Con la distancia normal a los puntos igual a 1.
    std::vector<Vec3> colors;
    int height = 0;  ///< Del vídeo.
    bool ground = false;
};

/// Los últimos resultados, de más a menos reciente.
template <class T>
class Recent {
public:
    explicit Recent(size_t limit) : limit_(limit) {}
    std::shared_ptr<const T> find(uint64_t key) {
        for (auto it = list_.begin(); it != list_.end(); ++it)
            if (it->first == key) {
                list_.splice(list_.begin(), list_, it);
                return it->second;
            }
        return nullptr;
    }
    std::shared_ptr<const T> keep(uint64_t key, T value) {
        list_.emplace_front(key, std::make_shared<const T>(std::move(value)));
        if (list_.size() > limit_) list_.pop_back();
        return list_.front().second;
    }

private:
    size_t limit_;
    std::list<std::pair<uint64_t, std::shared_ptr<const T>>> list_;
};

Footage footageOf(const CookContext& c) {
    Footage f;
    f.path = c.getPath("path");
    if (f.path.empty()) throw CookError("Elige un vídeo o la primera imagen de una secuencia");
    f.video = isVideo(extensionOf(f.path));
    if (f.video) {
        try {
            f.path = playableVideo(f.path, c.stopToken());
        } catch (const std::runtime_error&) {
            c.checkCancelled();
            throw;
        }
    }
    f.first = c.getInt("start");
    const int end = c.getInt("end");
    if (end > 0 && end < f.first) throw CookError("El último fotograma va antes que el primero");
    if (f.video) {
        f.last = readVideoFrame(f.path, 0).count;
        if (f.first > f.last) throw CookError("El vídeo solo tiene " + std::to_string(f.last) + " fotogramas");
        if (end > 0) f.last = std::min(f.last, end);
    } else {
        std::error_code error;
        if (!std::filesystem::exists(f.file(f.first), error)) throw CookError("No existe el archivo «" + toUtf8(f.file(f.first)) + "»");
        f.last = f.first;
        while (f.last - f.first < kMaxFrames && (end == 0 || f.last < end) && std::filesystem::exists(f.file(f.last + 1), error)) ++f.last;
    }
    if (f.last - f.first >= kMaxFrames) throw CookError("La toma es demasiado larga: como mucho, " + std::to_string(kMaxFrames) + " fotogramas. Elige un tramo");
    return f;
}

Shot follow(CookContext& c, const Footage& footage) {
    Shot shot;
    shot.frames = footage.last - footage.first + 1;
    const int height = c.getInt("height");
    FeatureTracker tracker(c.getInt("count"));
    // Abrir las imágenes es lo más lento: varias a la vez, si no son enormes.
    size_t batch = 1;
    for (int next = 0; next < shot.frames;) {
        c.checkCancelled();
        std::vector<TrackFrame> frames(std::min(batch, size_t(shot.frames - next)));
        std::vector<std::array<int, 2>> sizes(frames.size());
        parallelFor(frames.size(), 1, [&](size_t i) { frames[i] = footage.read(footage.first + next + int(i), height, sizes[i]); });
        for (size_t i = 0; i < frames.size(); ++i, ++next) {
            c.checkCancelled();
            if (next == 0) {
                shot.size = sizes[0];
                shot.height = frames[0].height;
                shot.width = shot.height * sizes[0][0] / sizes[0][1];
                if (size_t(sizes[0][0]) * size_t(sizes[0][1]) <= 9'000'000) batch = 4;
            }
            if (sizes[i] != shot.size) throw CookError("El fotograma " + std::to_string(footage.first + next) + " no mide lo mismo que el primero");
            tracker.add(frames[i]);
        }
    }
    shot.tracks = tracker.finish();
    // Al reducir se redondea el ancho; así las dos direcciones miden igual.
    const float stretch = float(shot.width / std::max(1., std::round(shot.width)));
    for (Track& t : shot.tracks)
        for (Vec2& p : t.places) p.x() *= stretch;
    return shot;
}

/// Calcula la solución, o devuelve la que ya se calculó: solo cambia con el vídeo y los ajustes.
std::shared_ptr<const Placed> solution(CookContext& c, uint64_t files) {
    static std::timed_mutex busy;
    static Recent<Shot> shots(3);
    static Recent<Placed> solutions(8);
    Hasher h;
    h.add(files);
    for (const char* name : {"start", "end", "height", "count"}) h.add(uint64_t(c.getInt(name)));
    const uint64_t shotKey = h.value();
    h.add(c.getFloat("fov"));
    h.add(c.getString("ground"));
    const uint64_t key = h.value();

    std::unique_lock lock(busy, std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(50))) c.checkCancelled();
    if (auto known = solutions.find(key)) return known;
    // Aislado: mientras espera, este hilo no debe ponerse con otro nodo que quiera el mismo cerrojo.
    return tbb::this_task_arena::isolate([&] {
        auto shot = shots.find(shotKey);
        if (!shot) shot = shots.keep(shotKey, follow(c, footageOf(c)));
        const double fov = c.getFloat("fov");
        Placed placed;
        placed.height = shot->size[1];
        placed.solution = solveCamera(shot->tracks, shot->frames, shot->width, shot->height, fov > 0 ? focalOfFov(fov, shot->height) : 0, c.stopToken());
        c.checkCancelled();
        if (placed.solution.problem.empty()) placed.ground = placeSolution(placed.solution, 1, c.getString("ground") == "find");
        for (const SolvedPoint& p : placed.solution.points) placed.colors.push_back(shot->tracks[size_t(p.track)].color);
        return solutions.keep(key, std::move(placed));
    });
}

/// La cámara de un fotograma. Si no se pudo resolver, la que tocaría entre las de al lado.
SolvedCamera cameraAt(const CameraSolution& s, int index) {
    const int count = int(s.cameras.size());
    index = std::clamp(index, 0, count - 1);
    if (s.cameras[size_t(index)].solved) return s.cameras[size_t(index)];
    int a = index, b = index;
    while (a >= 0 && !s.cameras[size_t(a)].solved) --a;
    while (b < count && !s.cameras[size_t(b)].solved) ++b;
    if (a < 0) return s.cameras[size_t(std::min(b, count - 1))];
    if (b >= count) return s.cameras[size_t(a)];
    const SolvedCamera &p = s.cameras[size_t(a)], &q = s.cameras[size_t(b)];
    const double t = double(index - a) / double(b - a);
    SolvedCamera out = p;
    out.center = p.center + (q.center - p.center) * t;
    out.rotation = Eigen::Quaterniond(p.rotation).slerp(t, Eigen::Quaterniond(q.rotation)).toRotationMatrix();
    return out;
}

/// Pasa una cámara a los ajustes de la escena, con la misma cuenta que el render final.
void aim(SceneSettings& scene, const Vec3d& eye, const Vec3d& forward, const Vec3d& right, double reach, double fov) {
    Vec3d level = forward.cross(Vec3d::UnitY());
    level = level.norm() > 1e-4 ? Vec3d(level.normalized()) : Vec3d(Vec3d::UnitX());
    const Vec3d up = level.cross(forward);
    scene.hasCamera = true;
    scene.camera = eye.cast<float>();
    scene.target = Vec3d(eye + forward * reach).cast<float>();
    scene.fov = float(fov);
    scene.roll = float(std::atan2(-right.dot(up), right.dot(level)) * 180 / kPi);
}

std::string number(double value, int digits) {
    char text[32];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    std::string out = text;
    std::replace(out.begin(), out.end(), '.', ',');
    return out;
}

/// «3, 7-9 y 12», con los primeros tramos.
std::string unsolvedFrames(const CameraSolution& s) {
    std::vector<std::string> parts;
    const int count = int(s.cameras.size());
    for (int f = 0; f < count; ++f) {
        if (s.cameras[size_t(f)].solved) continue;
        int end = f;
        while (end + 1 < count && !s.cameras[size_t(end) + 1].solved) ++end;
        parts.push_back(end > f ? std::to_string(f + 1) + "-" + std::to_string(end + 1) : std::to_string(f + 1));
        f = end;
    }
    const bool cut = parts.size() > 5;
    if (cut) parts.resize(5);
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) out += (i == 0 ? "" : i + 1 == parts.size() && !cut ? " y " : ", ") + parts[i];
    return cut ? out + "…" : out;
}

uint64_t footageKey(const CookContext& c) {
    if (c.getString("path").empty()) return 0;
    const auto path = c.getPath("path");
    Hasher h;
    h.add(filesKey(c, {"path"}));
    h.add(isVideo(extensionOf(path)) ? uint64_t(0) : sequenceStamp(path));
    return h.value();
}

Geometry track(CookContext& c) {
    if (c.getString("path").empty()) throw CookError("Elige un vídeo o la primera imagen de una secuencia");
    const auto placed = solution(c, footageKey(c));
    const CameraSolution& s = placed->solution;
    if (!s.problem.empty()) throw CookError(s.problem);

    const double distance = c.getFloat("distance"), error = s.error * placed->height / s.height, fov = fovOfFocal(s.focal, s.height);
    if (s.error > 1) c.warn("El error medio es de " + number(error, 1) + " píxeles: la cámara puede resbalar. Prueba con más puntos, más alto de análisis o el campo de visión real");
    if (s.onlyTurns) c.warn("La cámara gira sin desplazarse: el giro vale, pero no se puede saber a qué distancia está nada, y todos los puntos quedan a la misma");
    else if (s.angle < 1) c.warn("La cámara se desplaza muy poco: las distancias son dudosas");
    if (s.focalUnsure) c.warn("Con este movimiento no se puede deducir el campo de visión: se han supuesto " + number(fov, 0) + " grados. Si sabes el real, escríbelo");
    if (const std::string lost = unsolvedFrames(s); !lost.empty()) c.warn("Sin resolver, contando desde el primero de la toma: " + lost + ". Ahí la cámara se calcula con los de al lado");
    if (c.frame() > int(s.cameras.size())) c.warn("La toma tiene " + std::to_string(s.cameras.size()) + " fotogramas: a partir de ahí la cámara se queda quieta");

    const Vec3d turn = c.getVec3("turn").cast<double>() * kPi / 180, move = c.getVec3("move").cast<double>();
    const Eigen::Matrix3d turned = (Eigen::AngleAxisd(turn.y(), Vec3d::UnitY()) * Eigen::AngleAxisd(turn.x(), Vec3d::UnitX()) * Eigen::AngleAxisd(turn.z(), Vec3d::UnitZ())).toRotationMatrix();
    std::vector<Vec3> positions;
    std::vector<float> errors;
    for (const SolvedPoint& p : s.points) {
        positions.push_back(Vec3d(turned * p.position * distance + move).cast<float>());
        errors.push_back(float(p.error * placed->height / s.height));
    }
    Geometry g = Geometry::fromPoints(std::move(positions));
    g.points.edit<Vec3>(attr::color) = placed->colors;
    g.points.edit<float>(attr::size).assign(g.pointCount(), float(distance * c.getFloat("size") / 100));
    g.points.edit<float>("track_error") = std::move(errors);

    const SolvedCamera camera = cameraAt(s, c.frame() - 1);
    SceneSettings scene;
    scene.autoGround = false;
    scene.groundHeight = float(move.y());
    aim(scene, turned * camera.center * distance + move, turned * camera.forward(), turned * camera.right(), distance, fov);
    scene.store(g);
    g.detail.edit<float>("track_error")[0] = float(error);
    return g;
}

}  // namespace

void registerCameraTrack(Registry& registry) {
    registry.add({.id = "camera_track", .label = "Seguir cámara", .category = category::compose,
                  .description = "Averigua cómo se movía la cámara de un vídeo, para añadirle objetos 3D. Conéctalo a la segunda entrada de «Escena» y haz el render con la misma forma de imagen que el vídeo. Los puntos muestran dónde está cada cosa. Al cambiar el vídeo o el análisis tarda un rato; luego es inmediato.",
                  .inputs = {},
                  .params = {ParamSpec::imageFile("path", "Vídeo o primera imagen").tip("Un vídeo, o una imagen de una secuencia numerada como «toma_0001.png». Los AVI se leen siempre; los MP4 y MOV, si está instalado ffmpeg."),
                             ParamSpec::integer("start", "Empieza en el número", 1, 0, 200).limits(0, 1000000)
                                 .tip("Fotograma del vídeo, o número de la imagen, que va en el primer fotograma. Pon el mismo que en «Leer imagen»."),
                             ParamSpec::integer("end", "Acaba en el número", 0, 0, 500).limits(0, 1000000).tip("0: hasta el final."),
                             ParamSpec::real("fov", "Campo de visión (grados)", 0, 0, 90).limits(0, 150).tip("En vertical. 0: lo deduce de las imágenes. Tiene que ser el mismo en toda la toma, sin zoom."),
                             ParamSpec::integer("count", "Puntos que sigue a la vez", 400, 100, 1500).limits(30, 5000),
                             ParamSpec::integer("height", "Alto de análisis (píxeles)", 540, 270, 1080).limits(120, 2160).tip("Reduce las imágenes para ir más rápido. Más alto, más exacto y más lento."),
                             ParamSpec::real("distance", "Distancia a la escena (m)", 5, 0.5, 50).limits(1e-3, 1e5)
                                 .tip("Un vídeo no dice el tamaño de las cosas: es la distancia normal de la cámara a los puntos."),
                             ParamSpec::choice("ground", "Suelo", {{"find", "Buscarlo en la imagen"}, {"camera", "Según la cámara"}})
                                 .tip("Pone la escena de pie con el plano que parece el suelo o, si no lo hay, suponiendo que la cámara iba derecha."),
                             ParamSpec::vector("turn", "Girar todo (grados)", Vec3(0, 0, 0), -180, 180), ParamSpec::vector("move", "Mover todo", Vec3(0, 0, 0), -10, 10),
                             ParamSpec::real("size", "Tamaño de los puntos (%)", 0.8, 0.1, 5).limits(0.01, 100)},
                  .cook = track, .externalKey = footageKey, .usesTime = [](const ParamMap&) { return true; }});
}

}  // namespace ff::nodes
