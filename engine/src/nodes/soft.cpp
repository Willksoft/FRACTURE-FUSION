#include "ff/inside.h"
#include "ff/mesh_ops.h"
#include "nodes/nodes.h"
#include "parallel.h"
#include "physics/soft_world.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace ff::nodes {
namespace {

constexpr size_t kMaxNodes = 300'000;

SoftSettings common(CookContext& c) {
    SoftSettings s;
    s.gravity = c.getVec3("gravity");
    s.ground = c.getBool("ground");
    s.groundHeight = float(c.getFloat("ground_height"));
    s.friction = float(c.getFloat("friction"));
    s.damping = float(c.getFloat("damping"));
    s.substeps = c.getInt("substeps");
    return s;
}

/// Qué puntos empiezan sujetos.
std::vector<char> pinned(CookContext& c, const Geometry& g) {
    const std::string& how = c.getString("pin");
    const auto& points = g.positions();
    std::vector<char> pin(points.size(), 0);
    const Bounds b = g.bounds();
    const Vec3 size = b.size();
    if (how == "attribute") {
        const auto* mark = g.points.find<float>(attr::pin);
        const auto* whole = g.points.find<int32_t>(attr::pin);
        if (!mark && !whole) throw CookError("Los puntos no tienen el atributo «pin». Ponlo antes con Expresión: f@pin = 1");
        for (size_t i = 0; i < pin.size(); ++i) pin[i] = mark ? (*mark)[i] != 0 : (*whole)[i] != 0;
    } else if (how == "top" || how == "bottom") {
        if (size.y() < 0.02f * b.diagonal()) throw CookError("El objeto es plano: no tiene parte alta ni baja. Usa las esquinas");
        const float margin = 0.02f * size.y();
        for (size_t i = 0; i < pin.size(); ++i)
            pin[i] = how == "top" ? points[i].y() >= b.max.y() - margin : points[i].y() <= b.min.y() + margin;
    } else if (how == "left") {
        for (size_t i = 0; i < pin.size(); ++i) pin[i] = points[i].x() <= b.min.x() + 0.01f * std::max(size.x(), 1e-6f);
    } else if (how == "corners") {
        // Las cuatro esquinas en los dos ejes en los que más se extiende.
        int thin = 0;
        size.minCoeff(&thin);
        const int u = (thin + 1) % 3, v = (thin + 2) % 3;
        for (const auto& [su, sv] : {std::pair{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}) {
            size_t best = 0;
            for (size_t i = 1; i < points.size(); ++i)
                if (float(su) * points[i][u] + float(sv) * points[i][v] > float(su) * points[best][u] + float(sv) * points[best][v]) best = i;
            pin[best] = 1;
        }
    }
    return pin;
}

class SoftSimulation : public Simulation {
public:
    void step(CookContext& c) override {
        obstacle_.set(c.hasInput(1) ? c.input(1) : Geometry{});
        if (c.frame() <= startFrame_) {
            // Mientras espera, todo está donde diga la entrada: al empezar no hay saltos.
            obstacle_.move(1);
            place(c.input(0));
            store();
            return;
        }
        if (const int release = c.getInt("release_frame"); release > 0 && c.frame() >= release) free();
        follow(c.input(0));
        world_.step(float(c.frameSeconds()), settings_, obstacle_, c.stopToken());
        c.checkCancelled();
        for (const Vec3& p : world_.x)
            if (!p.allFinite()) throw CookError("La simulación se ha descontrolado. Sube la precisión o baja las fuerzas");
        store();
    }

    size_t byteSize() const override { return start_.byteSize() + bytes_; }

protected:
    struct Frame {
        std::vector<Vec3> x, v;
        std::vector<int32_t> corners, row;  ///< Solo si la tela se ha roto.
    };

    virtual void free() = 0;
    /// Pone todo donde esté la entrada, sin velocidad añadida.
    virtual void place(const Geometry& now) = 0;
    /// Lleva lo sujeto a donde esté ahora la geometría de entrada.
    virtual void follow(const Geometry& now) = 0;

    void begin(CookContext& c) {
        settings_ = common(c);
        startFrame_ = c.getInt("start_frame");
        // El obstáculo empieza donde está en el primer fotograma.
        if (c.hasInput(1)) {
            obstacle_.set(c.input(1));
            obstacle_.move(1);
        }
        store();
    }
    void store() {
        Frame f{world_.x, world_.v, {}, {}};
        if (world_.row.size() > original_) f.corners = world_.corners, f.row = world_.row;
        bytes_ += (f.x.size() + f.v.size()) * sizeof(Vec3) + (f.corners.size() + f.row.size()) * sizeof(int32_t);
        frames_.push_back(std::move(f));
    }

    Geometry start_;
    SoftWorld world_;
    SoftSettings settings_;
    SoftObstacle obstacle_;
    std::vector<Frame> frames_;
    size_t original_ = 0, bytes_ = 0;
    int startFrame_ = 1;
};

// --- Tela ------------------------------------------------------------------------

class ClothSimulation : public SoftSimulation {
public:
    explicit ClothSimulation(CookContext& c) {
        start_ = c.input(0);
        if (start_.primCount() == 0) throw CookError("Hace falta una malla con caras, como una rejilla dividida");
        const std::vector<char> pin = pinned(c, start_);
        const auto* velocity = start_.points.find<Vec3>(attr::velocity);
        // Los puntos repetidos en el mismo sitio son uno solo para la tela.
        const Nearest nearest(start_);
        const float same = 1e-5f * start_.bounds().diagonal();
        particleOf_.resize(start_.pointCount());
        for (size_t i = 0; i < start_.pointCount(); ++i) {
            const auto close = nearest.pointsWithin(start_.positions()[i], same);
            const size_t first = close.empty() ? i : std::min(size_t(close.front()), i);
            if (first < i) {
                particleOf_[i] = particleOf_[first];
                continue;
            }
            particleOf_[i] = int32_t(world_.x.size());
            world_.x.push_back(start_.positions()[i]);
            world_.v.push_back(velocity ? (*velocity)[i] : Vec3(Vec3::Zero()));
            world_.row.push_back(int32_t(i));
        }
        original_ = world_.x.size();
        world_.rest = world_.goal = world_.x;
        world_.starts = start_.primStarts();
        for (int32_t v : start_.vertices()) world_.corners.push_back(particleOf_[size_t(v)]);
        world_.density = float(c.getFloat("density"));
        world_.stretch = float(c.getFloat("stretch"));
        world_.bend = float(c.getFloat("bend"));
        world_.w.assign(original_, 0);
        const auto thickness = float(c.getFloat("thickness"));
        world_.radius.assign(original_, thickness);
        world_.buildCloth();
        // Con más grosor que separación entre puntos, cada uno chocaría con miles.
        std::vector<float> spacing(original_, 0);
        for (const auto& l : world_.links)
            if (l.edge)
                for (int32_t p : {l.a, l.b}) spacing[size_t(p)] = std::max(spacing[size_t(p)], l.rest);
        for (size_t i = 0; i < original_; ++i) world_.radius[i] = std::min(thickness, spacing[i]);
        for (size_t i = 0; i < pin.size(); ++i)
            if (pin[i]) world_.w[size_t(particleOf_[i])] = 0, held_.push_back(int32_t(i));
        begin(c);
        settings_.thickness = thickness;
        settings_.selfCollide = c.getBool("self_collide");
        settings_.wind = c.getVec3("wind");
        settings_.airDrag = float(c.getFloat("air"));
        settings_.tear = float(c.getFloat("tear"));
        settings_.inflate = float(c.getFloat("inflate"));
        if (settings_.inflate > 0 && !isClosed(world_.tris)) c.warn("Solo se pueden inflar objetos cerrados");
    }

    Geometry result(CookContext& c) const override {
        const Frame& f = frames_.at(size_t(c.frame() - 1));
        Geometry g = start_;
        if (f.row.empty()) {
            auto& points = g.editPositions();
            auto& velocity = g.points.edit<Vec3>(attr::velocity);
            for (size_t i = 0; i < points.size(); ++i) {
                points[i] = f.x[size_t(particleOf_[i])];
                velocity[i] = f.v[size_t(particleOf_[i])];
            }
            return g;
        }
        Geometry torn;
        torn.points = start_.points.gather(f.row);
        torn.editPositions() = f.x;
        torn.points.edit<Vec3>(attr::velocity) = f.v;
        torn.setTopology(start_.primStarts(), f.corners);
        torn.prims = start_.prims;
        torn.detail = start_.detail;
        return torn;
    }

private:
    void free() override {
        if (held_.empty()) return;
        held_.clear();
        world_.releaseAll();
    }
    void place(const Geometry& now) override {
        if (now.pointCount() != start_.pointCount()) return;
        for (size_t i = 0; i < particleOf_.size(); ++i) world_.x[size_t(particleOf_[i])] = now.positions()[i];
        world_.goal = world_.x;
    }
    void follow(const Geometry& now) override {
        if (now.pointCount() != start_.pointCount()) return;
        for (int32_t i : held_) world_.goal[size_t(particleOf_[size_t(i)])] = now.positions()[size_t(i)];
    }

    std::vector<int32_t> particleOf_, held_;
};

// --- Cuerpos blandos ----------------------------------------------------------------

/// Cada objeto va dentro de una rejilla de cubos elásticos, y su superficie se
/// mueve con ellos: el coste no depende de cuántas caras tenga.
class SoftBodySimulation : public SoftSimulation {
public:
    explicit SoftBodySimulation(CookContext& c) {
        start_ = c.input(0);
        const TriMesh mesh = triangulate(start_);
        if (mesh.tris.empty() || !isClosed(mesh.tris))
            throw CookError("Hacen falta objetos cerrados. Prueba antes con Soldar puntos o Remallar");
        const std::vector<char> pin = pinned(c, start_);
        const auto* velocity = start_.points.find<Vec3>(attr::velocity);
        int32_t bodies = 0;
        const std::vector<int32_t> bodyOf = pieceOfPoint(start_, bodies);
        std::vector<Bounds> bounds(static_cast<size_t>(bodies));
        std::vector<Vec3> speed(size_t(bodies), Vec3::Zero());
        std::vector<int> count(size_t(bodies), 0);
        for (size_t i = 0; i < start_.pointCount(); ++i) {
            const auto b = size_t(bodyOf[i]);
            bounds[b].expand(start_.positions()[i]);
            if (velocity) speed[b] += (*velocity)[i];
            ++count[b];
        }
        float widest = 0;
        for (size_t b = 0; b < bounds.size(); ++b)
            if (count[b]) widest = std::max(widest, bounds[b].size().maxCoeff());
        if (!(widest > 0)) throw CookError("El objeto no tiene volumen");
        const float cell = widest / float(c.getInt("detail"));
        const float young = 20000 * std::pow(10.f, 2.7f * float(c.getFloat("firmness")));
        const auto density = float(c.getFloat("density"));

        // Cada cuerpo se queda solo con sus puntos.
        std::vector<TriMesh> parts(static_cast<size_t>(bodies));
        std::vector<int32_t> local(start_.pointCount());
        for (size_t i = 0; i < start_.pointCount(); ++i) {
            auto& points = parts[size_t(bodyOf[i])].points;
            local[i] = int32_t(points.size());
            points.push_back(mesh.points[i]);
        }
        for (const auto& t : mesh.tris) {
            auto& part = parts[size_t(bodyOf[size_t(t[0])])];
            part.tris.push_back({local[size_t(t[0])], local[size_t(t[1])], local[size_t(t[2])]});
        }
        surface_.resize(start_.pointCount());
        pointsOf_.resize(size_t(bodies));
        for (size_t i = 0; i < start_.pointCount(); ++i) pointsOf_[size_t(bodyOf[i])].push_back(int32_t(i));
        for (int32_t b = 0; b < bodies; ++b) {
            c.checkCancelled();
            if (parts[size_t(b)].tris.empty()) continue;
            addBody(b, std::move(parts[size_t(b)]), bounds[size_t(b)], cell, young, density);
            const Vec3 start = velocity ? Vec3(speed[size_t(b)] / float(count[size_t(b)])) : Vec3(Vec3::Zero());
            world_.v.resize(world_.x.size(), start);
        }
        original_ = world_.x.size();
        for (size_t i = 0; i < pin.size(); ++i)
            if (pin[i])
                for (size_t k = 0; k < 8; ++k)
                    if (surface_[i].weights[k] > 0.2f) mass_.try_emplace(surface_[i].nodes[k], world_.w[size_t(surface_[i].nodes[k])]);
        for (const auto& [node, unused] : mass_) world_.w[size_t(node)] = 0;
        world_.rest = world_.goal = world_.x;
        begin(c);
        settings_.thickness = 1e-3f * widest;
        settings_.plastic = float(c.getFloat("plastic"));
    }

    Geometry result(CookContext& c) const override {
        const Frame& f = frames_.at(size_t(c.frame() - 1));
        Geometry g = start_;
        auto& points = g.editPositions();
        auto& velocity = g.points.edit<Vec3>(attr::velocity);
        parallelFor(points.size(), 2048, [&](size_t i) {
            Vec3 p = Vec3::Zero(), v = Vec3::Zero();
            for (size_t k = 0; k < 8; ++k) {
                p += f.x[size_t(surface_[i].nodes[k])] * surface_[i].weights[k];
                v += f.v[size_t(surface_[i].nodes[k])] * surface_[i].weights[k];
            }
            points[i] = p;
            velocity[i] = v;
        });
        return g;
    }

private:
    void addBody(int32_t body, TriMesh mesh, const Bounds& box, float cell, float young, float density) {
        const Eigen::Vector3i size = ((box.size() / cell).array() - 0.02f).ceil().max(1.f).matrix().cast<int>();
        const Vec3 origin = box.center() - size.cast<float>() * (cell / 2);
        if (double(size.x()) * size.y() * size.z() > double(kMaxNodes) * 8) throw CookError("Demasiado detalle para un objeto tan alargado. Bájalo");
        const auto cellOf = [&](const Vec3& p) {
            const Eigen::Vector3i i = ((p - origin) / cell).array().floor().matrix().cast<int>();
            return Eigen::Vector3i(i.cwiseMax(0).cwiseMin(size - Eigen::Vector3i::Ones()));
        };
        const auto keyOf = [&](const Eigen::Vector3i& i) { return size_t(i.x()) + size_t(size.x()) * (size_t(i.y()) + size_t(size.y()) * size_t(i.z())); };
        std::vector<char> filled(size_t(size.x()) * size_t(size.y()) * size_t(size.z()), 0);

        // Sitios repartidos por la superficie: marcan sus cubos y luego chocan.
        std::vector<Vec3> samples;
        std::map<std::array<int, 3>, bool> taken;
        for (const auto& t : mesh.tris) {
            const Vec3 a = mesh.points[size_t(t[0])].cast<float>(), b = mesh.points[size_t(t[1])].cast<float>(), d = mesh.points[size_t(t[2])].cast<float>();
            const float longest = std::max({(b - a).norm(), (d - a).norm(), (d - b).norm()});
            const int n = std::max(1, int(std::ceil(longest / (cell * 0.5f))));
            for (int i = 0; i <= n; ++i)
                for (int j = 0; i + j <= n; ++j) {
                    const Vec3 p = a + (b - a) * (float(i) / float(n)) + (d - a) * (float(j) / float(n));
                    filled[keyOf(cellOf(p))] = 1;
                    const Vec3 q = p / (cell * 0.45f);
                    if (taken.try_emplace({int(std::lround(q.x())), int(std::lround(q.y())), int(std::lround(q.z()))}, true).second) samples.push_back(p);
                }
        }
        std::vector<Vec3> shellPoints;
        for (const Vec3d& p : mesh.points) shellPoints.push_back(p.cast<float>());
        std::vector<int32_t> shellStarts{0}, shellVertices;
        for (const auto& t : mesh.tris) {
            shellVertices.insert(shellVertices.end(), t.begin(), t.end());
            shellStarts.push_back(int32_t(shellVertices.size()));
        }
        const Geometry shell = Geometry::fromPolygons(std::move(shellPoints), std::move(shellStarts), std::move(shellVertices));
        const InsideTester inside(std::move(mesh));
        const auto at = [&](int x, int y, int z) { return Vec3(origin + Vec3(float(x), float(y), float(z)) * cell); };
        parallelFor(filled.size(), 256, [&](size_t k) {
            const int x = int(k % size_t(size.x())), y = int(k / size_t(size.x()) % size_t(size.y())), z = int(k / size_t(size.x()) / size_t(size.y()));
            if (!filled[k] && inside.contains((at(x, y, z) + Vec3::Constant(cell / 2)).cast<double>())) filled[k] = 1;
        });

        std::map<std::array<int, 3>, int32_t> nodes;
        std::map<std::pair<int32_t, int32_t>, float> links;
        std::vector<std::array<int32_t, 8>> cubes(filled.size());
        const auto first = world_.x.size();
        std::vector<float> mass;
        for (size_t k = 0; k < filled.size(); ++k) {
            if (!filled[k]) continue;
            const int x = int(k % size_t(size.x())), y = int(k / size_t(size.x()) % size_t(size.y())), z = int(k / size_t(size.x()) / size_t(size.y()));
            for (int n = 0; n < 8; ++n) {
                const std::array<int, 3> i{x + (n & 1), y + (n >> 1 & 1), z + (n >> 2)};
                const auto [it, isNew] = nodes.try_emplace(i, int32_t(world_.x.size()));
                if (isNew) world_.x.push_back(at(i[0], i[1], i[2])), mass.push_back(0);
                cubes[k][size_t(n)] = it->second;
                mass[size_t(it->second) - first] += density * cell * cell * cell / 8;
            }
            if (world_.x.size() > kMaxNodes) throw CookError("Demasiado detalle para tantos objetos. Bájalo");
            const auto& q = cubes[k];
            for (const std::array<int32_t, 4>& t : {std::array{q[0], q[3], q[5], q[6]}, std::array{q[7], q[4], q[2], q[1]}}) {
                const auto& x = world_.x;
                const Vec3 o = x[size_t(t[0])];
                const float volume = (x[size_t(t[1])] - o).cross(x[size_t(t[2])] - o).dot(x[size_t(t[3])] - o);
                if (volume > 0) world_.cells.push_back({t, volume});
                else world_.cells.push_back({{t[0], t[2], t[1], t[3]}, -volume});
            }
            // Aristas y diagonales: cada cubo resiste que lo estiren, lo tuerzan o lo aplasten.
            for (int a = 0; a < 8; ++a)
                for (int b = a + 1; b < 8; ++b) links[std::minmax(cubes[k][size_t(a)], cubes[k][size_t(b)])] += 1;
        }
        for (const auto& [pair, shared] : links) {
            const float length = (world_.x[size_t(pair.first)] - world_.x[size_t(pair.second)]).norm();
            world_.links.push_back({pair.first, pair.second, length, 1 / (young * cell * shared * 0.25f), false});
        }
        for (float m : mass) world_.w.push_back(1 / m);

        // Para chocar con otros cuerpos, cada partícula interior es una bola que
        // llega justo hasta la superficie.
        const Nearest surface(shell);
        bool any = false;
        world_.body.resize(world_.x.size(), body);
        world_.radius.resize(world_.x.size(), 0);
        for (size_t i = first; i < world_.x.size(); ++i)
            if (inside.contains(world_.x[i].cast<double>())) {
                world_.radius[i] = std::min((surface.surface(world_.x[i]).position - world_.x[i]).norm(), 0.8f * cell);
                any = true;
            }
        if (!any) std::fill(world_.radius.begin() + ptrdiff_t(first), world_.radius.end(), cell / 4);

        const auto attach = [&](const Vec3& p) {
            const Eigen::Vector3i i = cellOf(p);
            const Vec3 t = ((p - at(i.x(), i.y(), i.z())) / cell).cwiseMax(0.f).cwiseMin(1.f);
            SoftWorld::Skin s;
            s.nodes = cubes[keyOf(i)];
            for (int n = 0; n < 8; ++n)
                s.weights[size_t(n)] = (n & 1 ? t.x() : 1 - t.x()) * (n >> 1 & 1 ? t.y() : 1 - t.y()) * (n >> 2 ? t.z() : 1 - t.z());
            return s;
        };
        for (const Vec3& p : samples) world_.skin.push_back(attach(p));
        for (int32_t i : pointsOf_[size_t(body)]) {
            const Vec3& p = start_.positions()[size_t(i)];
            // Un punto suelto, sin caras, puede quedar fuera de la rejilla.
            if (filled[keyOf(cellOf(p))]) surface_[size_t(i)] = attach(p);
            else surface_[size_t(i)] = attach(samples.front());
        }
    }

    void free() override {
        for (const auto& [node, w] : mass_) world_.w[size_t(node)] = w;
        if (!mass_.empty()) world_.releaseAll();
        mass_.clear();
    }
    void follow(const Geometry& now) override {
        if (mass_.empty() || now.pointCount() != start_.pointCount()) return;
        const Vec3 move = moved(now);
        for (const auto& [node, unused] : mass_) world_.goal[size_t(node)] = world_.rest[size_t(node)] + move;
    }
    void place(const Geometry& now) override {
        if (now.pointCount() != start_.pointCount()) return;
        const Vec3 move = moved(now);
        for (size_t i = 0; i < world_.x.size(); ++i) world_.x[i] = world_.goal[i] = world_.rest[i] + move;
    }
    /// Movimiento medio de la entrada: los objetos la acompañan enteros.
    Vec3 moved(const Geometry& now) const {
        Vec3d move = Vec3d::Zero();
        for (size_t i = 0; i < now.pointCount(); ++i) move += (now.positions()[i] - start_.positions()[i]).cast<double>();
        return (move / double(now.pointCount())).cast<float>();
    }

    std::vector<SoftWorld::Skin> surface_;
    std::vector<std::vector<int32_t>> pointsOf_;
    std::map<int32_t, float> mass_;
};

std::vector<ParamSpec> withCommon(std::vector<ParamSpec> params) {
    params.push_back(ParamSpec::choice("pin", "Sujetar", {{"none", "Nada"}, {"corners", "Las esquinas"}, {"top", "Lo más alto"}, {"bottom", "Lo más bajo"},
                                                          {"left", "El lado izquierdo"}, {"attribute", "Atributo «pin»"}})
                         .tip("Lo sujeto sigue el movimiento de la entrada."));
    for (const ParamSpec& p : std::vector<ParamSpec>{
             ParamSpec::integer("release_frame", "Soltar en el fotograma", 0, 0, 200).limits(0, 1e6).tip("0: nunca se suelta."),
             ParamSpec::vector("gravity", "Gravedad", Vec3(0, -9.81f, 0), -20, 20).limits(-1000, 1000),
             ParamSpec::real("damping", "Freno", 0.5, 0, 10).limits(0, 1000),
             ParamSpec::real("friction", "Rozamiento", 0.4, 0, 1).limits(0, 10),
             ParamSpec::boolean("ground", "Suelo", true),
             ParamSpec::real("ground_height", "Altura del suelo", 0, -5, 5),
             ParamSpec::integer("start_frame", "Empieza en el fotograma", 1, 1, 100).limits(1, 1e6),
             ParamSpec::integer("substeps", "Precisión", 15, 5, 60).limits(1, 500)
                 .tip("Pasos de cálculo por fotograma. Súbelo si se estira demasiado o algo la atraviesa.")})
        params.push_back(p);
    return params;
}

}  // namespace

void registerSoft(Registry& registry) {
    registry.add({.id = "cloth", .label = "Tela", .category = category::simulate,
                  .description = "La malla cae, se arruga y cubre los obstáculos. Puede romperse, ondear con el viento o inflarse.",
                  .inputs = {{"Malla"}, {"Obstáculos", true}},
                  .params = withCommon({ParamSpec::real("stretch", "Elasticidad", 0, 0, 1).limits(0, 10),
                                        ParamSpec::real("bend", "Rigidez al doblarse", 0.2, 0, 1).limits(0, 2).tip("0: seda. 1: cartón."),
                                        ParamSpec::real("density", "Peso (kg/m²)", 0.2, 0.05, 2).limits(1e-3, 1e3),
                                        ParamSpec::real("thickness", "Grosor para chocar", 0.01, 0.002, 0.1).limits(1e-5, 1e3),
                                        ParamSpec::boolean("self_collide", "Chocar consigo misma", true),
                                        ParamSpec::real("tear", "Se rompe al estirarse", 0, 0, 2).limits(0, 100)
                                            .tip("0: nunca. 0.3: cuando se estira un 30 %."),
                                        ParamSpec::real("inflate", "Inflar", 0, 0, 200).limits(0, 1e5).tip("Presión del aire dentro de un objeto cerrado."),
                                        ParamSpec::vector("wind", "Viento (m/s)", Vec3(0, 0, 0), -20, 20),
                                        ParamSpec::real("air", "Agarre del aire", 0.3, 0, 2).limits(0, 100)}),
                  .simulate = [](CookContext& c) { return std::make_unique<ClothSimulation>(c); }});
    registry.add({.id = "soft_bodies", .label = "Cuerpos blandos", .category = category::simulate,
                  .description = "Objetos de gelatina, goma o plastilina que se aplastan y rebotan.",
                  .inputs = {{"Objetos cerrados"}, {"Obstáculos", true}},
                  .params = withCommon({ParamSpec::real("firmness", "Dureza", 0.35, 0, 1).limits(0, 1.5),
                                        ParamSpec::real("plastic", "Se queda deformado", 0, 0, 1).limits(0, 1).tip("0: goma. 1: plastilina."),
                                        ParamSpec::real("density", "Densidad (kg/m³)", 1000, 100, 8000).limits(1, 1e5),
                                        ParamSpec::integer("detail", "Detalle", 10, 3, 30).limits(1, 100)
                                            .tip("Cubos elásticos a lo largo del objeto más grande.")}),
                  .simulate = [](CookContext& c) { return std::make_unique<SoftBodySimulation>(c); }});
}

}  // namespace ff::nodes
