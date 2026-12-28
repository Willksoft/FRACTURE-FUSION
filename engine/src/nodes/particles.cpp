#include "ff/bvh.h"
#include "ff/mesh_ops.h"
#include "nodes/nodes.h"
#include "noise.h"
#include "parallel.h"
#include "random.h"

#include <algorithm>
#include <cmath>

namespace ff::nodes {
namespace {

constexpr size_t kMaxParticles = 2'000'000;

struct Particle {
    Vec3 position = Vec3::Zero(), velocity = Vec3::Zero();
    float age = 0, life = 1, size = 0.02f;
    int32_t id = 0;
};

Vec3 randomDirection(Random& random) {
    const double z = random.unit() * 2 - 1, turn = random.unit() * 2 * kPi, r = std::sqrt(std::max(0.0, 1 - z * z));
    return Vec3(float(r * std::cos(turn)), float(z), float(r * std::sin(turn)));
}

/// Lugares de los que salen partículas, con más probabilidad cuanto más área.
class Source {
public:
    Source(const Geometry& g, const std::string& where, double minSpeed) : geometry_(g) {
        velocity_ = g.points.find<Vec3>(attr::velocity);
        if (g.primCount() == 0) {
            for (size_t i = 0; i < g.pointCount(); ++i)
                if (speedAt(int(i)) >= minSpeed) loose_.push_back(int32_t(i));
            return;
        }
        mesh_ = triangulate(g);
        const auto* inside = g.prims.find<int32_t>(attr::inside);
        double total = 0;
        for (size_t i = 0; i < mesh_.tris.size(); ++i) {
            const auto& t = mesh_.tris[i];
            const bool cut = inside && (*inside)[size_t(mesh_.sourcePrim[i])];
            if ((where == "cuts") != cut && where != "all") continue;
            if (minSpeed > 0 && (speedAt(t[0]) + speedAt(t[1]) + speedAt(t[2])) / 3 < minSpeed) continue;
            const Vec3d &a = mesh_.points[size_t(t[0])], &b = mesh_.points[size_t(t[1])], &c = mesh_.points[size_t(t[2])];
            const double area = (b - a).cross(c - a).norm();
            if (!(area > 0)) continue;
            cumulative_.push_back(total += area);
            triangle_.push_back(int32_t(i));
        }
    }

    bool empty() const { return cumulative_.empty() && loose_.empty(); }

    void place(Random& random, Vec3& position, Vec3& velocity, Vec3& normal) const {
        velocity = Vec3::Zero();
        if (!loose_.empty()) {
            const auto i = size_t(loose_[std::min(size_t(random.unit() * double(loose_.size())), loose_.size() - 1)]);
            position = geometry_.positions()[i];
            normal = randomDirection(random);
            if (velocity_) velocity = (*velocity_)[i];
            return;
        }
        const auto it = std::upper_bound(cumulative_.begin(), cumulative_.end(), random.unit() * cumulative_.back());
        const auto& t = mesh_.tris[size_t(triangle_[std::min(size_t(it - cumulative_.begin()), triangle_.size() - 1)])];
        const double r = std::sqrt(random.unit()), s = random.unit();
        const double w[3] = {1 - r, r * (1 - s), r * s};
        Vec3d p = Vec3d::Zero();
        for (size_t k = 0; k < 3; ++k) {
            p += w[k] * mesh_.points[size_t(t[k])];
            if (velocity_) velocity += float(w[k]) * (*velocity_)[size_t(t[k])];
        }
        const Vec3d n = (mesh_.points[size_t(t[1])] - mesh_.points[size_t(t[0])])
                            .cross(mesh_.points[size_t(t[2])] - mesh_.points[size_t(t[0])]);
        normal = n.normalized().cast<float>();
        position = p.cast<float>();
    }

private:
    double speedAt(int point) const { return velocity_ ? double((*velocity_)[size_t(point)].norm()) : 0; }

    const Geometry& geometry_;
    const std::vector<Vec3>* velocity_;
    TriMesh mesh_;
    std::vector<double> cumulative_;
    std::vector<int32_t> triangle_, loose_;
};

class ParticleSimulation : public Simulation {
public:
    explicit ParticleSimulation(CookContext& c) {
        emit(c);
        store();
    }

    void step(CookContext& c) override {
        move(c);
        emit(c);
        store();
    }

    Geometry result(CookContext& c) const override {
        const auto& now = frames_.at(size_t(c.frame() - 1));
        std::vector<Vec3> positions(now.size());
        std::vector<Vec3> velocity(now.size());
        std::vector<float> size(now.size()), age(now.size());
        const double shrink = c.getFloat("shrink");
        for (size_t i = 0; i < now.size(); ++i) {
            positions[i] = now[i].position;
            velocity[i] = now[i].velocity;
            age[i] = std::min(now[i].age / now[i].life, 1.f);
            size[i] = now[i].size * float(1 - shrink * double(age[i]));
        }
        Geometry g = Geometry::fromPoints(std::move(positions));
        g.points.edit<Vec3>(attr::velocity) = std::move(velocity);
        g.points.edit<float>(attr::size) = std::move(size);
        g.points.edit<float>(attr::age) = std::move(age);
        return g;
    }

    size_t byteSize() const override { return bytes_; }

private:
    void store() {
        frames_.push_back(live_);
        frames_.back().shrink_to_fit();
        bytes_ += live_.size() * sizeof(Particle);
    }

    void emit(CookContext& c) {
        const int first = c.getInt("start_frame"), last = first + c.getInt("duration") - 1;
        double wanted = 0;
        if (c.frame() == first) wanted += c.getInt("burst");
        if (c.frame() >= first && c.frame() <= last) wanted += c.getFloat("rate") * c.frameSeconds();
        pending_ += wanted;
        const auto count = size_t(pending_);
        if (count == 0) return;
        pending_ -= double(count);
        if (live_.size() + count > kMaxParticles)
            throw CookError("Son demasiadas partículas. Baja la cantidad o la duración");
        const Source source(c.input(0), c.getString("where"), c.getFloat("min_speed"));
        if (source.empty()) return;

        const auto seed = uint64_t(c.getInt("seed"));
        const Vec3 velocity = c.getVec3("velocity");
        const auto outward = float(c.getFloat("outward")), inherit = float(c.getFloat("inherit"));
        const double spread = c.getFloat("spread"), life = c.getFloat("life"), size = c.getFloat("size");
        const double vary = c.getFloat("variation");
        const size_t start = live_.size();
        live_.resize(start + count);
        parallelFor(count, 512, [&](size_t i) {
            Particle& p = live_[start + i];
            p.id = nextId_ + int32_t(i);
            Random random(seed, uint64_t(p.id));
            Vec3 normal, moving;
            source.place(random, p.position, moving, normal);
            p.velocity = velocity + normal * outward + moving * inherit +
                         randomDirection(random) * float(spread * std::cbrt(random.unit()));
            p.life = float(std::max(life * (1 - vary * random.unit()), 1e-3));
            p.size = float(size * (1 - vary * random.unit()));
            // Salen a lo largo de todo el fotograma y no en oleadas.
            p.position += (p.velocity + moving * (1 - inherit)) * float(random.unit() * c.frameSeconds() * 0.999);
        });
        nextId_ += int32_t(count);
    }

    void move(CookContext& c) {
        const auto dt = float(c.frameSeconds());
        std::erase_if(live_, [&](const Particle& p) { return p.age + dt >= p.life * 0.9999f; });
        const Vec3 gravity = c.getVec3("gravity"), wind = c.getVec3("wind");
        const double drag = c.getFloat("drag"), turbulence = c.getFloat("turbulence");
        const double frequency = 1 / std::max(c.getFloat("turbulence_size"), 1e-3);
        const auto bounce = float(c.getFloat("bounce")), friction = float(c.getFloat("friction"));
        const bool ground = c.getBool("ground");
        const auto height = float(c.getFloat("ground_height"));
        const auto keep = float(std::exp(-drag * double(dt)));
        const double time = c.seconds();

        Bvh bvh;
        std::vector<Vec3> normals;
        if (c.hasInput(1) && c.input(1).primCount() > 0) {
            const TriMesh mesh = triangulate(c.input(1));
            bvh = Bvh(c.input(1).positions(), mesh.tris);
            for (const auto& t : mesh.tris)
                normals.push_back((mesh.points[size_t(t[1])] - mesh.points[size_t(t[0])])
                                      .cross(mesh.points[size_t(t[2])] - mesh.points[size_t(t[0])])
                                      .normalized()
                                      .cast<float>());
        }
        parallelFor(live_.size(), 512, [&](size_t i) {
            Particle& p = live_[i];
            p.age += dt;
            Vec3 air = wind;
            if (turbulence > 0) {
                const Vec3d at = p.position.cast<double>() * frequency;
                for (int k = 0; k < 3; ++k)
                    air[k] += float(turbulence * fractalNoise(at + Vec3d(0, -time * 0.6, 31.7 * k), 2, uint64_t(k) + 11));
            }
            // El aire arrastra: la velocidad tiende a la suya.
            p.velocity = air + (p.velocity - air) * keep + gravity * dt;
            Vec3 left = p.velocity * dt;
            const float skin = std::max(p.size * 0.5f, 1e-4f);
            for (int tries = 0; tries < 3; ++tries) {
                const float length = left.norm();
                if (!(length > 1e-7f)) break;
                RayHit hit;
                if (!bvh.empty()) hit = bvh.closest({p.position, left / length, length + skin});
                if (!hit) {
                    p.position += left;
                    break;
                }
                Vec3 n = normals[size_t(hit.triangle)];
                if (n.dot(left) > 0) n = -n;
                p.position += left / length * std::max(hit.t - skin, 0.f);
                collide(p, n, bounce, friction);
                left = p.velocity * dt * std::clamp(1 - hit.t / length, 0.f, 1.f);
            }
            if (ground && p.position.y() < height + skin) {
                p.position.y() = height + skin;
                collide(p, Vec3::UnitY(), bounce, friction);
            }
        });
    }

    static void collide(Particle& p, const Vec3& n, float bounce, float friction) {
        const float into = p.velocity.dot(n);
        if (into >= 0) return;
        const Vec3 along = p.velocity - n * into;
        p.velocity = along * std::max(1 - friction, 0.f) - n * into * bounce;
    }

    std::vector<Particle> live_;
    std::vector<std::vector<Particle>> frames_;
    double pending_ = 0;
    int32_t nextId_ = 0;
    size_t bytes_ = 0;
};

/// Coloca una copia de un objeto en cada punto.
Geometry copyToPoints(CookContext& c) {
    const Geometry &model = c.input(0), &where = c.input(1);
    const size_t copies = where.pointCount(), n = model.pointCount();
    if (copies == 0 || n == 0) return {};
    if (copies * std::max(n, model.vertexCount()) > 60'000'000)
        throw CookError("Son demasiadas copias. Usa menos puntos o un objeto más sencillo");
    const auto* size = where.points.find<float>(attr::size);
    const auto* velocity = where.points.find<Vec3>(attr::velocity);
    const bool useSize = c.getBool("use_size") && size;
    const double scale = c.getFloat("scale"), vary = c.getFloat("variation");
    const bool turn = c.getBool("random_turn");
    const auto seed = uint64_t(c.getInt("seed"));
    const Vec3 center = model.bounds().center();
    // Con el tamaño de cada punto, el objeto mide de lado a lado lo que diga el punto.
    const double unit = useSize ? 1 / std::max(double(model.bounds().size().maxCoeff()), 1e-9) : 1;

    std::vector<Vec3> points(copies * n), speeds(velocity ? copies * n : 0);
    std::vector<int32_t> piece(copies * n), primPiece(copies * model.primCount());
    std::vector<int32_t> starts(copies * model.primCount() + 1, 0), vertices(copies * model.vertexCount());
    parallelFor(copies, 64, [&](size_t i) {
        if (i % 64 == 0) c.checkCancelled();
        Random random(seed, i);
        Eigen::Quaternionf q = Eigen::Quaternionf::Identity();
        const double s = scale * unit * (1 - vary * random.unit()) * (useSize ? double((*size)[i]) : 1);
        if (turn) {
            const double a = random.unit(), b = random.unit() * 2 * kPi, d = random.unit() * 2 * kPi;
            q = Eigen::Quaternionf(float(std::sqrt(1 - a) * std::sin(b)), float(std::sqrt(1 - a) * std::cos(b)),
                                   float(std::sqrt(a) * std::sin(d)), float(std::sqrt(a) * std::cos(d)));
        }
        for (size_t k = 0; k < n; ++k) {
            points[i * n + k] = where.positions()[i] + q * ((model.positions()[k] - center) * float(s));
            piece[i * n + k] = int32_t(i);
            if (velocity) speeds[i * n + k] = (*velocity)[i];
        }
        for (size_t k = 0; k < model.primCount(); ++k) {
            starts[i * model.primCount() + k + 1] = int32_t(i * model.vertexCount()) + model.primStarts()[k + 1];
            primPiece[i * model.primCount() + k] = int32_t(i);
        }
        for (size_t k = 0; k < model.vertexCount(); ++k)
            vertices[i * model.vertexCount() + k] = int32_t(i * n) + model.vertices()[k];
    });
    Geometry g = Geometry::fromPolygons(std::move(points), std::move(starts), std::move(vertices));
    // Cada copia conserva los atributos del objeto, como su material.
    std::vector<int32_t> pointRows(g.pointCount()), primRows(g.primCount());
    for (size_t i = 0; i < pointRows.size(); ++i) pointRows[i] = int32_t(i % n);
    for (size_t i = 0; i < primRows.size(); ++i) primRows[i] = int32_t(i % model.primCount());
    std::vector<Vec3> placed = g.positions();
    g.points = model.points.gather(pointRows);
    g.editPositions() = std::move(placed);
    g.prims = model.prims.gather(primRows);
    g.points.edit<int32_t>(attr::piece) = std::move(piece);
    g.prims.edit<int32_t>(attr::piece) = std::move(primPiece);
    if (velocity) g.points.edit<Vec3>(attr::velocity) = std::move(speeds);
    separateCurves(g, n);
    return g;
}

}  // namespace

void registerParticles(Registry& registry) {
    registry.add(
        {.id = "particles", .label = "Partículas", .category = category::simulate,
         .description = "Lanza partículas desde un objeto: polvo, chispas o escombros. Con «Solo donde se mueve», "
                        "salen de las piezas que se rompen.",
         .inputs = {{"Origen"}, {"Obstáculos", true}},
         .params = {ParamSpec::real("rate", "Partículas por segundo", 1000, 0, 20000).limits(0, 1e7),
                    ParamSpec::integer("burst", "Golpe inicial", 0, 0, 10000).limits(0, 2e6)
                        .tip("Partículas que salen todas a la vez en el primer fotograma de emisión."),
                    ParamSpec::integer("start_frame", "Empieza en el fotograma", 1, 1, 100).limits(1, 1e6),
                    ParamSpec::integer("duration", "Fotogramas emitiendo", 100000, 1, 200).limits(1, 1e6),
                    ParamSpec::choice("where", "Salen de", {{"all", "Toda la superficie"}, {"cuts", "Los cortes"},
                                                            {"outside", "El exterior"}}),
                    ParamSpec::real("min_speed", "Solo donde se mueve (m/s)", 0, 0, 10).limits(0, 1e4)
                        .tip("Velocidad mínima del origen en un sitio para que salgan de él. 0: de todas partes."),
                    ParamSpec::vector("velocity", "Velocidad", Vec3(0, 0, 0), -20, 20),
                    ParamSpec::real("outward", "Hacia fuera", 1, 0, 10).limits(-1e4, 1e4),
                    ParamSpec::real("spread", "Dispersión", 0.5, 0, 10).limits(0, 1e4),
                    ParamSpec::real("inherit", "Heredar movimiento", 0.5, 0, 1).limits(-10, 10),
                    ParamSpec::real("life", "Vida (segundos)", 2, 0.1, 10).limits(0.01, 1e4),
                    ParamSpec::real("size", "Tamaño", 0.03, 0.005, 0.2).limits(1e-5, 1e3),
                    ParamSpec::real("variation", "Variación", 0.5, 0, 1).limits(0, 1),
                    ParamSpec::real("shrink", "Encoger con la edad", 0.5, 0, 1).limits(0, 1),
                    ParamSpec::vector("gravity", "Gravedad", Vec3(0, -9.81f, 0), -20, 20).limits(-1000, 1000),
                    ParamSpec::real("drag", "Freno del aire", 0.5, 0, 5).limits(0, 1000),
                    ParamSpec::vector("wind", "Viento", Vec3(0, 0, 0), -10, 10),
                    ParamSpec::real("turbulence", "Turbulencia", 0, 0, 10).limits(0, 1000),
                    ParamSpec::real("turbulence_size", "Tamaño de los remolinos", 1, 0.1, 5).limits(0.001, 1000),
                    ParamSpec::real("bounce", "Rebote", 0.3, 0, 1).limits(0, 1),
                    ParamSpec::real("friction", "Rozamiento", 0.3, 0, 1).limits(0, 1),
                    ParamSpec::boolean("ground", "Suelo", true),
                    ParamSpec::real("ground_height", "Altura del suelo", 0, -5, 5),
                    ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9)},
         .simulate = [](CookContext& c) { return std::make_unique<ParticleSimulation>(c); }});
    registry.add({.id = "copy_to_points", .label = "Copiar en puntos", .category = category::create,
                  .description = "Pone una copia de un objeto en cada punto, por ejemplo para convertir partículas en piedras.",
                  .inputs = {{"Objeto"}, {"Puntos"}},
                  .params = {ParamSpec::real("scale", "Escala", 1, 0.01, 3).limits(0, 1e4),
                             ParamSpec::boolean("use_size", "Usar el tamaño de cada partícula", true),
                             ParamSpec::real("variation", "Variación de tamaño", 0, 0, 1).limits(0, 1),
                             ParamSpec::boolean("random_turn", "Girar al azar", true),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9)},
                  .cook = copyToPoints});
}

}  // namespace ff::nodes
