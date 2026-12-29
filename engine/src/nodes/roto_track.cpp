// Recorte a mano y seguimiento de puntos sobre vídeo.
#include "compositing.h"
#include "ff/roto.h"
#include "nodes/nodes.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ff::nodes {
namespace {

const Picture& picture(const CookContext& c, size_t input) {
    if (const auto& p = c.input(input).picture) return *p;
    throw CookError("Aquí hace falta una imagen. Para convertir una escena en imagen, usa «Renderizar escena»");
}

Geometry deliver(CookContext& c, Picture p) {
    c.checkCancelled();
    Geometry g;
    g.picture = std::make_shared<const Picture>(std::move(p));
    return g;
}

Geometry cut(CookContext& c) {
    const Picture& in = picture(c, 0);
    const Roto roto = Roto::parse(c.getString("shape"));
    const std::vector<Vec2> points = c.getBool("animate") ? roto.at(c.frame()) : roto.keys().front().points;
    const std::vector<float> inside = rotoFill(rotoOutline(points, c.getBool("smooth")), in.width, in.height);
    Picture mask(in.width, in.height);
    for (size_t i = 0; i < inside.size(); ++i) mask.color[i].setConstant(std::min(inside[i], 1.f));
    if (const auto feather = float(c.getFloat("feather")) / 100 * float(in.height); feather > 0) mask.color = blurred(mask, feather, c.stopToken());
    if (c.getBool("invert"))
        for (Vec4& v : mask.color) v = Vec4::Ones() - v;
    if (c.getString("mode") == "mask") return deliver(c, std::move(mask));
    Picture out = in;
    parallelFor(out.color.size(), 4096, [&](size_t i) {
        out.color[i] *= mask.color[i].x();
        if (mask.color[i].x() > 0) return;
        // Lo recortado no tapa nada al componer por distancia.
        if (!out.depth.empty()) out.depth[i] = std::numeric_limits<float>::infinity();
        if (!out.normal.empty()) out.normal[i].setZero();
    });
    return deliver(c, std::move(out));
}

/// Brillo de una imagen, con las sombras y las luces repartidas como las ve el ojo.
struct Gray {
    int width = 0, height = 0;
    std::vector<float> value;

    Gray() = default;
    explicit Gray(const Picture& p) : width(p.width), height(p.height), value(p.color.size()) {
        parallelFor(value.size(), 4096, [&](size_t i) {
            const Vec4& c = p.color[i];
            value[i] = std::sqrt(std::clamp(c.x() * 0.2126f + c.y() * 0.7152f + c.z() * 0.0722f, 0.f, 4.f));
        });
    }
    /// Fuera de la imagen se repite el borde.
    float at(int x, int y) const { return value[size_t(std::clamp(y, 0, height - 1)) * size_t(width) + size_t(std::clamp(x, 0, width - 1))]; }
    float sample(const Vec2& p) const {
        const float u = p.x() - 0.5f, v = p.y() - 0.5f;
        const int x = int(std::floor(u)), y = int(std::floor(v));
        const float fx = u - float(x), fy = v - float(y);
        return (at(x, y) * (1 - fx) + at(x + 1, y) * fx) * (1 - fy) + (at(x, y + 1) * (1 - fx) + at(x + 1, y + 1) * fx) * fy;
    }
};

/// Trozo cuadrado de imagen que se busca en la siguiente.
struct Pattern {
    int radius = 0, step = 1;  ///< En lecturas, separadas `step` píxeles.
    std::vector<float> value;
    float size = 0;  ///< Contraste.

    Pattern() = default;
    Pattern(const Gray& image, const Vec2& center, int pixels, int step_) : radius(std::max(pixels / step_, 2)), step(step_) {
        for (int y = -radius; y <= radius; ++y)
            for (int x = -radius; x <= radius; ++x) value.push_back(read(image, center + Vec2(float(x * step), float(y * step))));
        float mean = 0;
        for (float v : value) mean += v / float(value.size());
        for (float& v : value) {
            v -= mean;
            size += v * v;
        }
        size = std::sqrt(size);
    }
    /// Un patrón sin contraste se parece a todo.
    bool useful() const { return size > 0.004f * float(2 * radius + 1); }

    /// Parecido con la imagen en ese lugar: 1 es igual, aunque cambie la luz.
    float compare(const Gray& image, const Vec2& center) const {
        double sum = 0, square = 0, both = 0;
        size_t i = 0;
        for (int y = -radius; y <= radius; ++y)
            for (int x = -radius; x <= radius; ++x, ++i) {
                const double v = read(image, center + Vec2(float(x * step), float(y * step)));
                sum += v, square += v * v, both += v * value[i];
            }
        const double other = std::sqrt(std::max(square - sum * sum / double(value.size()), 0.));
        return other > 1e-4 * (2 * radius + 1) && size > 0 ? float(both / (other * double(size))) : 0.f;
    }

private:
    /// Al leer de lejos se promedia, para no saltarse detalles.
    float read(const Gray& image, const Vec2& p) const {
        if (step == 1) return image.sample(p);
        float sum = 0;
        const int n = std::min(step, 4);
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i)
                sum += image.at(int(std::floor(p.x() + (float(i) + 0.5f) / float(n) * float(step) - float(step) / 2)),
                                int(std::floor(p.y() + (float(j) + 0.5f) / float(n) * float(step) - float(step) / 2)));
        return sum / float(n * n);
    }
};

class Tracking final : public Simulation {
public:
    explicit Tracking(CookContext& c) {
        const Picture& plate = picture(c, 0);
        width_ = plate.width, height_ = plate.height;
        const auto h = float(height_);
        radius_ = std::max(int(c.getFloat("pattern") / 200 * h), 3);
        search_ = std::max(int(c.getFloat("search") / 100 * h), 2);
        coarse_ = std::clamp(radius_ / 6, 1, 8);
        const Gray image(plate);
        std::vector<Vec2> start;
        for (const char* name : {"point", "point2"}) {
            if (start.size() == 1 && !c.getBool("two")) break;
            const Vec3 p = c.getVec3(name);
            start.emplace_back((0.5f + p.x()) * float(width_), (0.5f - p.y()) * h);
            const Vec2& at = start.back();
            const std::string which = c.getBool("two") ? (start.size() == 1 ? "El primer punto" : "El segundo punto") : "El punto";
            if (!inside(at)) throw CookError(which + " está fuera de la imagen");
            first_.push_back(patterns(image, at));
            if (!first_.back().fine.useful())
                throw CookError(which + " está en una zona lisa que no se puede seguir. Ponlo sobre algo con contraste, como una esquina");
        }
        if (start.size() == 2 && (start[0] - start[1]).norm() < 2) throw CookError("Los dos puntos están en el mismo lugar");
        last_ = first_;
        lost_.assign(start.size(), 0);
        places_.push_back(std::move(start));
    }

    void step(CookContext& c) override {
        const Picture& plate = picture(c, 0);
        if (plate.width != width_ || plate.height != height_)
            throw CookError("La imagen cambia de tamaño en el fotograma " + std::to_string(c.frame()));
        const Gray image(plate);
        const std::vector<Vec2>& before = places_.back();
        std::vector<Vec2> now = before;
        for (size_t i = 0; i < now.size(); ++i) {
            c.checkCancelled();
            if (lost_[i]) continue;
            // Se espera que siga moviéndose como hasta ahora.
            Vec2 guess = before[i];
            if (places_.size() > 1) guess += before[i] - places_[places_.size() - 2][i];
            auto [place, score] = find(image, first_[i], guess);
            if (score < 0.8f) {
                // Ha girado o cambiado de tamaño: se compara con el fotograma anterior.
                const auto other = find(image, last_[i], guess);
                if (other.second > score) std::tie(place, score) = other;
            }
            if (score < 0.5f || !inside(place)) {
                lost_[i] = c.frame();
                continue;
            }
            now[i] = place;
            last_[i] = patterns(image, place);
        }
        places_.push_back(std::move(now));
    }

    Geometry result(CookContext& c) const override {
        const Picture& plate = picture(c, 0);
        const std::vector<Vec2>&start = places_.front(), &now = places_[size_t(c.frame() - 1)];
        for (size_t i = 0; i < lost_.size(); ++i)
            if (lost_[i] && c.frame() >= lost_[i])
                c.warn((lost_.size() == 1 ? std::string("El punto") : i == 0 ? std::string("El primer punto") : std::string("El segundo punto")) + " se pierde en el fotograma " +
                       std::to_string(lost_[i]) + ". Prueba con otro, o aumenta la zona de búsqueda");
        // De un lugar del primer fotograma al mismo lugar en este: turn * (p - start) + now.
        Eigen::Matrix2f turn = Eigen::Matrix2f::Identity();
        if (start.size() == 2) {
            const Vec2 a = start[1] - start[0], b = now[1] - now[0];
            const float x = a.dot(b) / a.squaredNorm(), y = (a.x() * b.y() - a.y() * b.x()) / a.squaredNorm();
            if (x * x + y * y > 1e-8f) turn << x, -y, y, x;
        }
        const std::string& mode = c.getString("mode");
        if (mode == "steady") return deliver(c, resampled(plate, width_, height_, turn, now[0] - turn * start[0], c.stopToken()));
        if (mode == "show") return deliver(c, marked(plate, now));
        if (!c.hasInput(1)) throw CookError("Conecta la imagen que debe moverse con el punto");
        const Picture& attached = picture(c, 1);
        const Vec2 shift((float(attached.width) - float(width_)) / 2, (float(attached.height) - float(height_)) / 2);
        const Eigen::Matrix2f back = turn.inverse();
        return deliver(c, resampled(attached, width_, height_, back, start[0] + shift - back * now[0], c.stopToken()));
    }

    size_t byteSize() const override { return sizeof *this + places_.size() * (sizeof places_[0] + first_.size() * sizeof(Vec2)); }

private:
    struct Patterns {
        Pattern coarse, fine;
    };
    Patterns patterns(const Gray& image, const Vec2& at) const { return {Pattern(image, at, radius_, coarse_), Pattern(image, at, radius_, 1)}; }
    bool inside(const Vec2& p) const { return p.x() >= 0 && p.y() >= 0 && p.x() <= float(width_) && p.y() <= float(height_); }

    /// Lugar más parecido alrededor de `guess`, y cuánto se parece.
    std::pair<Vec2, float> find(const Gray& image, const Patterns& wanted, const Vec2& guess) const {
        const auto best = [&](const Pattern& pattern, const Vec2& center, int reach, int step) {
            const int side = 2 * reach + 1;
            std::vector<float> scores(size_t(side) * size_t(side));
            parallelFor(scores.size(), 16, [&](size_t i) {
                scores[i] = pattern.compare(image, center + Vec2(float((int(i) % side - reach) * step), float((int(i) / side - reach) * step)));
            });
            const auto i = int(std::max_element(scores.begin(), scores.end()) - scores.begin());
            Vec2 at((i % side - reach) * float(step), (i / side - reach) * float(step));
            const float top = scores[size_t(i)];
            if (step == 1) {
                // Entre píxeles: la cima de la curva que pasa por los tres valores.
                const auto peak = [&](int apart, bool edge) {
                    if (edge) return 0.f;
                    const float a = scores[size_t(i - apart)], b = scores[size_t(i + apart)], bend = a - 2 * top + b;
                    return bend < -1e-9f ? std::clamp((a - b) / (2 * bend), -0.5f, 0.5f) : 0.f;
                };
                at += Vec2(peak(1, i % side == 0 || i % side == side - 1), peak(side, i / side == 0 || i / side == side - 1));
            }
            return std::pair(Vec2(center + at), top);
        };
        Vec2 center = guess;
        if (coarse_ > 1) center = best(wanted.coarse, guess, (search_ + coarse_ - 1) / coarse_, coarse_).first;
        return best(wanted.fine, center, coarse_ > 1 ? coarse_ + 1 : search_, 1);
    }

    /// La imagen con una marca donde está cada punto.
    Picture marked(Picture p, const std::vector<Vec2>& points) const {
        const int thick = std::max(height_ / 400, 1);
        for (const Vec2& at : points) {
            const int cx = int(at.x()), cy = int(at.y()), r = radius_;
            const auto dot = [&](int x, int y) {
                if (x >= 0 && y >= 0 && x < p.width && y < p.height) p.at(x, y) = Vec4(1, 0.25f, 0.02f, 1);
            };
            for (int t = 0; t < thick; ++t)
                for (int k = -r; k <= r; ++k) {
                    for (const int side : {-r - t, r + t}) dot(cx + k, cy + side), dot(cx + side, cy + k);
                    if (std::abs(k) <= r / 3) dot(cx + k, cy + t), dot(cx + t, cy + k);
                }
        }
        return p;
    }

    int width_ = 0, height_ = 0, radius_ = 0, search_ = 0, coarse_ = 1;
    std::vector<Patterns> first_, last_;
    std::vector<int> lost_;                  ///< Fotograma en el que se pierde cada punto, o 0.
    std::vector<std::vector<Vec2>> places_;  ///< De cada fotograma, en píxeles.
};

}  // namespace

void registerRotoTrack(Registry& registry) {
    registry.add({.id = "image_roto", .label = "Recorte a mano", .category = category::compose,
                  .description = "Recorta la imagen con un contorno. Con el nodo seleccionado, arrastra los puntos sobre la imagen; doble clic añade uno, o quita el que esté debajo. Para ver también lo de fuera, muestra el nodo anterior.",
                  .inputs = {{"Imagen"}},
                  .params = {ParamSpec::choice("mode", "Resultado", {{"cut", "La imagen recortada"}, {"mask", "Una máscara"}}),
                             ParamSpec::boolean("smooth", "Curva suave", true),
                             ParamSpec::real("feather", "Borde difuminado (% del alto)", 0.3, 0, 10).limits(0, 50),
                             ParamSpec::boolean("invert", "Al revés", false),
                             ParamSpec::boolean("animate", "Cambia con el tiempo", false)
                                 .tip("Al mover un punto, la forma se guarda en el fotograma actual, y entre dos fotogramas avanza sola."),
                             ParamSpec::text("shape", "Puntos", "-0.25 0.25\n0.25 0.25\n0.25 -0.25\n-0.25 -0.25\n")
                                 .tip("Uno por línea, desde el centro y en partes del ancho y del alto. «@12» empieza los del fotograma 12.")},
                  .cook = cut, .usesTime = [](const ParamMap& p) { return std::get<bool>(p.at("animate")); }});
    registry.add({.id = "image_track", .label = "Seguir un punto", .category = category::compose,
                  .description = "Sigue algo que se mueve en un vídeo, para pegarle otra imagen o para quitar el temblor. Los puntos se ponen en el fotograma 1, arrastrándolos sobre la imagen.",
                  .inputs = {{"Vídeo"}, {"Lo que se pega", true}},
                  .params = {ParamSpec::choice("mode", "Resultado", {{"show", "Ver el seguimiento"}, {"attach", "Mover la otra imagen con el punto"}, {"steady", "El vídeo sin moverse"}}),
                             ParamSpec::vector("point", "Punto", Vec3(0, 0, 0), -0.5, 0.5).tip("Desde el centro, en partes del ancho y del alto. El tercer valor no se usa."),
                             ParamSpec::boolean("two", "Con dos puntos", false).tip("Así se siguen también el giro y el tamaño."),
                             ParamSpec::vector("point2", "Segundo punto", Vec3(0.2f, 0, 0), -0.5, 0.5),
                             ParamSpec::real("pattern", "Tamaño de lo que se sigue (% del alto)", 8, 1, 30).limits(0.5, 100),
                             ParamSpec::real("search", "Zona de búsqueda (% del alto)", 8, 1, 30).limits(0.5, 50).tip("Cuánto puede moverse de un fotograma a otro.")},
                  .simulate = [](CookContext& c) { return std::make_unique<Tracking>(c); }});
}

}  // namespace ff::nodes
