#include "ff/render/film_job.h"

#include "ff/cooker.h"
#include "ff/files.h"
#include "ff/look.h"
#include "ff/picture.h"
#include "ff/sequence.h"
#include "ff/sound.h"
#include "ff/texture.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>

namespace ff {
namespace {

/// Cambia cuando el mismo proyecto da otras imágenes con un programa más nuevo.
constexpr uint64_t kVersion = 1;

/// Huella de lo que se dibuja. Es la misma en todos los ordenadores que calculan lo mismo.
class Print {
public:
    void add(uint64_t v) {
        v = (state_ ^ v) * 0xbf58476d1ce4e5b9ull;
        v = (v ^ (v >> 29)) * 0x94d049bb133111ebull;
        state_ = v ^ (v >> 32);
    }
    void add(double v) { add(std::bit_cast<uint64_t>(v)); }
    void add(std::string_view text) {
        add(uint64_t(text.size()));
        uint64_t word = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            word = word << 8 | uint8_t(text[i]);
            if (i % 8 == 7) add(word);
        }
        add(word);
    }
    uint64_t value() const { return state_; }

private:
    uint64_t state_ = 0x9e3779b97f4a7c15ull;
};

class Fingerprints {
public:
    uint64_t of(const Geometry& g) {
        Print p;
        for (const AttributeTable* table : {&g.points, &g.prims, &g.detail}) {
            p.add(uint64_t(table->size()));
            for (const auto& name : table->names()) {
                p.add(std::string_view(name));
                const bool image = name == "texture" || name.ends_with("_texture") || name.ends_with("environment");
                std::visit([&](const auto& column) { add(p, column, image); }, *table->data(name));
            }
        }
        for (const auto* list : {&g.primStarts(), &g.vertices()}) add(p, *list, false);
        for (const auto& v : g.volumes) {
            for (int s : v->size) p.add(uint64_t(s));
            for (float x : {v->origin.x(), v->origin.y(), v->origin.z(), v->voxel, v->densityScale, v->opacity, v->color.x(), v->color.y(), v->color.z()}) p.add(double(x));
            for (uint16_t d : v->density) p.add(uint64_t(d));
            for (uint8_t h : v->heat) p.add(uint64_t(h));
        }
        if (g.picture) {
            p.add(uint64_t(g.picture->width));
            for (const Vec4& c : g.picture->color)
                for (int k = 0; k < 4; ++k) p.add(uint64_t(std::bit_cast<uint32_t>(c[k])));
        }
        return p.value();
    }

private:
    void add(Print& p, const std::vector<float>& column, bool) {
        for (float v : column) p.add(uint64_t(std::bit_cast<uint32_t>(v)));
    }
    void add(Print& p, const std::vector<Vec3>& column, bool) {
        for (const Vec3& v : column) {
            p.add(uint64_t(std::bit_cast<uint32_t>(v.x())) << 32 | std::bit_cast<uint32_t>(v.y()));
            p.add(uint64_t(std::bit_cast<uint32_t>(v.z())));
        }
    }
    void add(Print& p, const std::vector<int32_t>& column, bool image) {
        int32_t last = 0;
        uint64_t print = 0;
        for (int32_t v : column) {
            if (!image) p.add(uint64_t(uint32_t(v)));
            else {
                if (v != last) print = picture(v), last = v;
                p.add(print);
            }
        }
    }
    /// El número de una imagen depende del orden en que se abrió: lo que cuenta es lo que hay en su archivo.
    uint64_t picture(int32_t id) {
        if (id == 0) return 0;
        if (const auto it = pictures_.find(id); it != pictures_.end()) return it->second;
        Print p;
        try {
            p.add(std::string_view(textures::source(id).bytes));
        } catch (const std::runtime_error&) {
            p.add(uint64_t(1));
        }
        return pictures_[id] = p.value();
    }
    std::map<int32_t, uint64_t> pictures_;
};

/// La imagen entera dentro de otro tamaño, con bandas negras si no tiene la misma forma.
Image fitted(const Image& in, int width, int height) {
    if (in.width == width && in.height == height) return in;
    Image out{width, height, std::vector<uint8_t>(size_t(width) * size_t(height) * 4, 0)};
    const double scale = std::max(double(in.width) / width, double(in.height) / height);
    const int taps = std::clamp(int(std::ceil(scale)), 1, 8);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            double sum[3] = {};
            for (int s = 0; s < taps * taps; ++s) {
                const double u = (x + (s % taps + 0.5) / taps - width / 2.0) * scale + in.width / 2.0 - 0.5;
                const double v = (y + (s / taps + 0.5) / taps - height / 2.0) * scale + in.height / 2.0 - 0.5;
                if (u < -0.5 || v < -0.5 || u > in.width - 0.5 || v > in.height - 0.5) continue;
                const int x0 = int(std::floor(u)), y0 = int(std::floor(v));
                const double a = u - x0, b = v - y0;
                for (int k = 0; k < 4; ++k) {
                    const uint8_t* p = in.pixel(std::clamp(x0 + k % 2, 0, in.width - 1), std::clamp(y0 + k / 2, 0, in.height - 1));
                    const double w = (k % 2 ? a : 1 - a) * (k / 2 ? b : 1 - b);
                    for (int c = 0; c < 3; ++c) sum[c] += w * p[c];
                }
            }
            uint8_t* p = &out.rgba[4 * (size_t(y) * size_t(width) + size_t(x))];
            for (int c = 0; c < 3; ++c) p[c] = uint8_t(std::lround(sum[c] / (taps * taps)));
            p[3] = 255;
        }
    return out;
}

std::string hex(uint64_t v) {
    char text[17];
    const auto end = std::to_chars(text, text + 16, v, 16).ptr;
    return {text, end};
}

}  // namespace

struct FilmJob::Impl {
    Graph graph;
    NodeId target;
    std::filesystem::path base, folder;
    FilmJobOptions options;
    int from, to;  ///< Lo que hace esta parte.
    Cooker cooker;
    Fingerprints prints;
    OrbitCamera camera;
    bool framed = false;

    Impl(Graph g, NodeId node, std::filesystem::path dir, FilmJobOptions o) : graph(std::move(g)), target(node), base(std::move(dir)), options(std::move(o)) {
        if (!graph.find(target)) throw std::invalid_argument("El proyecto no tiene ningún nodo que mostrar");
        if (options.output.empty()) throw std::invalid_argument("Falta el archivo donde guardar la película");
        if (options.last == 0) options.last = std::max(options.first, graph.timeline().last);
        if (options.first < 1 || options.last < options.first) throw std::invalid_argument("Los fotogramas empiezan en 1 y van en orden");
        const int count = options.last - options.first + 1;
        if (const std::string kind = extensionOf(options.output); options.subtitles && kind != "avi" && kind != "mp4") throw std::invalid_argument("Los subtítulos se guardan con un vídeo avi o mp4");
        if (options.parts < 1 || options.part < 1 || options.part > options.parts) throw std::invalid_argument("La parte se escribe como 1/3: la primera de tres");
        if (options.parts > count) throw std::invalid_argument("Hay más partes que fotogramas");
        from = options.first + int(int64_t(count) * (options.part - 1) / options.parts);
        to = options.first + int(int64_t(count) * options.part / options.parts) - 1;
        options.image.fps = graph.timeline().fps;
        FilmRenderer check(options.image);
        if (options.parts == 1) SequenceWriter possible(options.output, options.first, options.last, graph.timeline().fps);  // por si falta algo para guardarla
        folder = options.output;
        folder += ".fotogramas";
    }

    std::filesystem::path file(int frame, const char* kind) const {
        std::string name = std::to_string(frame);
        return folder / fromUtf8(std::string(6 - std::min<size_t>(6, name.size()), '0') + name + kind);
    }

    /// Cómo es la imagen, aparte de lo que se ve en ella.
    uint64_t manner() const {
        const FilmOptions& i = options.image;
        Print p;
        for (uint64_t v : {kVersion, uint64_t(i.width), uint64_t(i.height), uint64_t(i.quality)}) p.add(v);
        for (double v : {i.fps, double(i.shutter), double(i.glow), double(i.vignette)}) p.add(v);
        return p.value();
    }

    /// Lo que se ve en un fotograma y en el anterior, del que sale la estela del movimiento.
    uint64_t recipe(int frame) const {
        Print p;
        p.add(manner());
        p.add(Cooker::recipe(graph, target, base, 1));  // de él sale el encuadre si no hay cámara
        p.add(Cooker::recipe(graph, target, base, std::max(1, frame - 1)));
        p.add(Cooker::recipe(graph, target, base, frame));
        return p.value();
    }

    std::shared_ptr<const Geometry> cook(int frame, const std::stop_token& stop) {
        const CookResult r = cooker.cook(graph, target, base, stop, frame);
        if (r.cancelled) throw std::runtime_error("Se ha interrumpido la película");
        if (r.geometry) return r.geometry;
        for (const auto& [id, report] : r.reports)
            if (report.state == NodeReport::State::Error) throw std::runtime_error("Fotograma " + std::to_string(frame) + ", nodo «" + graph.find(id)->name + "»: " + report.message);
        throw std::runtime_error("No se ha podido calcular el fotograma " + std::to_string(frame));
    }

    /// Con lo mismo a la vista, el mismo número, aunque se llegue a ello de otra forma.
    uint64_t content(int frame, const std::stop_token& stop) {
        const auto geometry = cook(frame, stop);
        Print p;
        p.add(prints.of(*geometry));
        if (!geometry->picture && !SceneSettings::of(*geometry).hasCamera) {
            frameAll(stop);
            for (float v : {camera.target.x(), camera.target.y(), camera.target.z(), camera.distance}) p.add(double(v));
        }
        return p.value();
    }
    uint64_t seen(int frame, const std::stop_token& stop) {
        Print p;
        p.add(manner());
        p.add(content(std::max(1, frame - 1), stop));
        p.add(content(frame, stop));
        return p.value();
    }

    void frameAll(const std::stop_token& stop) {
        if (framed) return;
        const Bounds bounds = cook(1, stop)->bounds();
        if (bounds.valid()) camera.frame(bounds, float(options.image.width) / float(options.image.height));
        framed = true;
    }

    struct Stamp {
        std::string recipe, content;
    };
    /// Vacío si el fotograma no está hecho.
    std::optional<Stamp> stamp(int frame) const {
        std::error_code problem;
        if (!std::filesystem::exists(file(frame, ".png"), problem) || !std::filesystem::exists(file(frame, ".txt"), problem)) return {};
        try {
            const std::string text = readFile(file(frame, ".txt"));
            const size_t a = text.find('\n'), b = a == std::string::npos ? a : text.find('\n', a + 1);
            if (b == std::string::npos) return {};
            return Stamp{text.substr(0, a), text.substr(a + 1, b - a - 1)};
        } catch (const std::runtime_error&) {
            return {};
        }
    }
    void write(int frame, uint64_t made, uint64_t shown) const { writeFileSafely(file(frame, ".txt"), hex(made) + "\n" + hex(shown) + "\n"); }

    bool run(const Watch& watch, const std::stop_token& stop) {
        std::error_code problem;
        std::filesystem::create_directories(folder, problem);
        if (problem) throw std::runtime_error("No se puede crear la carpeta «" + toUtf8(folder) + "»");
        Progress progress{.total = to - from + 1};
        const auto tell = [&] {
            if (watch) watch(progress);
        };
        const auto check = [&] {
            if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido la película");
        };
        // Antes de dibujar nada: si falta un sonido, mejor saberlo ya.
        const int fps = graph.timeline().fps;
        std::optional<Sound> sound;
        std::string said;
        if (const std::string kind = extensionOf(options.output); options.parts == 1 && (kind == "avi" || kind == "mp4")) {
            const double start = double(options.first - 1) / fps, end = double(options.last) / fps;
            const auto cues = between(soundtrack(graph, target, base, stop), start, end);
            if (std::any_of(cues.begin(), cues.end(), [](const SoundCue& cue) { return !cue.file.empty(); })) sound = mix(cues, end - start, stop);
            if (options.subtitles) said = subtitles(cues, end - start);
        }
        std::vector<int> pending;
        for (int f = from; f <= to; ++f) {
            check();
            const auto old = stamp(f);
            if (old && old->recipe == hex(recipe(f))) ++progress.done, ++progress.reused, progress.frame = f;
            else pending.push_back(f);
        }
        tell();

        FilmRenderer film(options.image);
        const int warm = FilmRenderer::warmup(options.image.quality);
        int ready = -1;  // hasta qué fotograma está al día la luz acumulada
        double spent = 0;
        int drawn = 0;
        const auto draw = [&](int frame) {
            const auto geometry = cook(frame, stop);
            if (geometry->picture) {
                film.cut();
                return fitted(geometry->picture->opaque(), options.image.width, options.image.height);
            }
            const SceneSettings scene = SceneSettings::of(*geometry);
            if (scene.fade <= 0) {
                film.cut();
                Image black{options.image.width, options.image.height, std::vector<uint8_t>(size_t(options.image.width) * size_t(options.image.height) * 4, 0)};
                for (size_t i = 3; i < black.rgba.size(); i += 4) black.rgba[i] = 255;
                return black;
            }
            if (!scene.hasCamera) frameAll(stop);
            return film.frame(geometry, camera, stop);
        };
        for (size_t i = 0; i < pending.size(); ++i) {
            check();
            const int f = pending[i];
            const uint64_t made = recipe(f), shown = seen(f, stop);
            if (const auto old = stamp(f); old && old->content == hex(shown)) {
                write(f, made, shown);
                ++progress.reused;
            } else {
                const auto start = std::chrono::steady_clock::now();
                std::filesystem::remove(file(f, ".txt"), problem);  // mientras se rehace, la imagen vieja no vale
                // La luz de un fotograma viene en parte de los anteriores: si no se acaban de hacer, se repasan.
                if (ready != f - 1) {
                    film.cut();
                    for (int g = std::max(1, f - warm); g < f; ++g) draw(g);
                }
                savePng(draw(f), file(f, ".png"));
                write(f, made, shown);
                ready = f;
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                // El primero tarda más: en cuanto hay otros, no cuenta.
                if (drawn == 1) spent = 0;
                spent = drawn <= 1 ? seconds : spent * 0.9 + seconds * 0.1;
                ++drawn;
            }
            progress.frame = f;
            ++progress.done;
            if (drawn > 1) progress.secondsLeft = spent * double(pending.size() - i - 1);
            tell();
        }
        if (options.parts > 1) return false;

        progress.joining = true;
        progress.secondsLeft = -1;
        tell();
        SequenceWriter writer(options.output, options.first, options.last, fps);
        if (sound) writer.sound(std::move(*sound));
        for (int f = options.first; f <= options.last; ++f) {
            check();
            Image image;
            try {
                image = loadImage(file(f, ".png"));
            } catch (const std::runtime_error&) {
                std::filesystem::remove(file(f, ".txt"), problem);
                throw std::runtime_error("La imagen del fotograma " + std::to_string(f) + " está estropeada. Repite la orden y se volverá a hacer");
            }
            writer.add(image, f);
        }
        writer.finish();
        if (options.subtitles) writeFileSafely(std::filesystem::path(options.output).replace_extension(".srt"), said);
        return true;
    }
};

FilmJob::FilmJob(Graph graph, NodeId target, std::filesystem::path baseDir, FilmJobOptions options)
    : impl_(std::make_unique<Impl>(std::move(graph), target, std::move(baseDir), std::move(options))) {}
FilmJob::~FilmJob() = default;
bool FilmJob::run(const Watch& watch, std::stop_token stop) { return impl_->run(watch, stop); }
std::filesystem::path FilmJob::folder() const { return impl_->folder; }

}  // namespace ff
