#include "ff/mesh_ops.h"
#include "nodes/nodes.h"
#include "parallel.h"
#include "physics/rigid_world.h"
#include "random.h"

#include <Eigen/SVD>

#include <algorithm>

namespace ff::nodes {
namespace {

/// Movimiento sin deformación que mejor lleva unos puntos a otros.
Eigen::Isometry3f rigidFit(const std::vector<Vec3>& from, const std::vector<Vec3>& to) {
    Eigen::Isometry3f result = Eigen::Isometry3f::Identity();
    if (from.size() != to.size() || from.empty()) return result;
    Vec3d a = Vec3d::Zero(), b = Vec3d::Zero();
    for (size_t i = 0; i < from.size(); ++i) {
        a += from[i].cast<double>();
        b += to[i].cast<double>();
    }
    a /= double(from.size());
    b /= double(from.size());
    Eigen::Matrix3d cov = Eigen::Matrix3d::Zero();
    for (size_t i = 0; i < from.size(); ++i)
        cov += (to[i].cast<double>() - b) * (from[i].cast<double>() - a).transpose();
    const Eigen::JacobiSVD<Eigen::Matrix3d> svd(cov, Eigen::ComputeFullU | Eigen::ComputeFullV);
    Eigen::Matrix3d flip = Eigen::Matrix3d::Identity();
    if ((svd.matrixU() * svd.matrixV().transpose()).determinant() < 0) flip(2, 2) = -1;
    const Eigen::Matrix3d turn = svd.matrixU() * flip * svd.matrixV().transpose();
    result.linear() = turn.cast<float>();
    result.translation() = (b - turn * a).cast<float>();
    return result;
}

class RigidSimulation : public Simulation {
public:
    explicit RigidSimulation(CookContext& c) : start_(c.input(0)), startFrame_(c.getInt("start_frame")) {
        if (start_.pointCount() == 0) throw CookError("No hay nada que simular");
        int32_t count = 0;
        pieceOf_ = pieceOfPoint(start_, count);
        const auto& points = start_.positions();
        const auto* velocity = start_.points.find<Vec3>(attr::velocity);

        std::vector<RigidWorld::Piece> pieces(static_cast<size_t>(count));
        std::vector<Vec3d> sum(size_t(count), Vec3d::Zero()), speed(size_t(count), Vec3d::Zero());
        std::vector<double> n(size_t(count), 0);
        for (size_t i = 0; i < points.size(); ++i) {
            const auto p = size_t(pieceOf_[i]);
            sum[p] += points[i].cast<double>();
            if (velocity) speed[p] += (*velocity)[i].cast<double>();
            n[p] += 1;
        }
        const bool ground = c.getBool("ground"), anchor = c.getBool("anchor");
        const auto height = float(c.getFloat("ground_height"));
        const float touch = height + std::max(start_.bounds().diagonal() * 1e-3f, 1e-4f);
        for (size_t p = 0; p < pieces.size(); ++p)
            if (n[p] > 0) {
                pieces[p].center = (sum[p] / n[p]).cast<float>();
                pieces[p].velocity = (speed[p] / n[p]).cast<float>();
            }
        bool buried = false;
        for (size_t i = 0; i < points.size(); ++i) {
            auto& p = pieces[size_t(pieceOf_[i])];
            p.hull.push_back(points[i] - p.center);
            // Lo que ya sale lanzado no está sujeto.
            p.anchored = p.anchored || (anchor && points[i].y() <= touch && p.velocity.isZero());
            buried = buried || (ground && points[i].y() < height - 0.05f * start_.bounds().diagonal());
        }
        if (buried && !anchor) c.warn("Parte del objeto empieza por debajo del suelo y saldrá empujada hacia arriba");

        RigidSettings s;
        s.gravity = c.getVec3("gravity");
        s.ground = ground;
        s.groundHeight = height;
        s.anchorToGround = anchor;
        s.strength = c.getFloat("strength");
        s.spread = c.getFloat("spread");
        s.density = float(c.getFloat("density"));
        s.friction = float(c.getFloat("friction"));
        s.bounce = float(c.getFloat("bounce"));
        s.substeps = c.getInt("substeps");
        auto bonds = s.strength > 0 ? findBonds(start_, pieceOf_, count) : std::vector<Bond>{};
        if (s.strength > 0 && bonds.empty())
            c.warn("No hay piezas pegadas entre sí: la resistencia solo afecta a objetos fracturados");
        if (c.hasInput(1)) obstacle_ = c.input(1);
        world_ = std::make_unique<RigidWorld>(std::move(pieces), std::move(bonds),
                                              obstacle_.primCount() ? &obstacle_ : nullptr, s);
        frames_.push_back(world_->state());
        rest_ = frames_[0];
    }

    void step(CookContext& c) override {
        if (c.frame() <= startFrame_) {
            frames_.push_back(frames_.back());
            return;
        }
        Eigen::Isometry3f move = Eigen::Isometry3f::Identity();
        if (c.hasInput(1)) move = rigidFit(obstacle_.positions(), c.input(1).positions());
        world_->step(c.frameSeconds(), move);
        frames_.push_back(world_->state());
    }

    Geometry result(CookContext& c) const override {
        const auto& now = frames_.at(size_t(c.frame() - 1));
        Geometry g = start_;
        auto& velocity = g.points.edit<Vec3>(attr::velocity);
        auto& points = g.editPositions();
        parallelFor(points.size(), 4096, [&](size_t i) {
            const auto p = size_t(pieceOf_[i]);
            const Vec3 arm = now[p].rotation * (points[i] - rest_[p].position);
            points[i] = now[p].position + arm;
            velocity[i] = now[p].velocity + now[p].spin.cross(arm);
        });
        return g;
    }

    size_t byteSize() const override {
        return start_.byteSize() + frames_.size() * rest_.size() * sizeof(PieceState);
    }

private:
    Geometry start_, obstacle_;
    int startFrame_;
    std::vector<int32_t> pieceOf_;
    std::unique_ptr<RigidWorld> world_;
    std::vector<PieceState> rest_;
    std::vector<std::vector<PieceState>> frames_;
};

Geometry setVelocity(CookContext& c) {
    Geometry g = c.input(0);
    if (g.pointCount() == 0) return g;
    const Vec3 velocity = c.getVec3("velocity"), spin = c.getVec3("spin");
    const double variation = c.getFloat("random");
    int32_t count = 0;
    const auto piece = pieceOfPoint(g, count);
    const Vec3 center = g.bounds().center();
    auto& v = g.points.edit<Vec3>(attr::velocity);
    for (size_t i = 0; i < v.size(); ++i) {
        Random random(uint64_t(c.getInt("seed")), uint64_t(piece[i]));
        Vec3 jitter;
        for (int k = 0; k < 3; ++k) jitter[k] = float((random.unit() * 2 - 1) * variation);
        const Vec3 turn = spin * float(kPi / 180);
        v[i] = velocity + turn.cross(g.positions()[i] - center) + jitter;
    }
    return g;
}

}  // namespace

void registerRigid(Registry& registry) {
    registry.add({.id = "set_velocity", .label = "Velocidad", .category = category::simulate,
                  .description = "Da un impulso inicial a un objeto antes de simularlo, como el de un proyectil.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::vector("velocity", "Velocidad (m/s)", Vec3(0, 0, 0), -30, 30),
                             ParamSpec::vector("spin", "Giro (grados/s)", Vec3(0, 0, 0), -360, 360),
                             ParamSpec::real("random", "Variación por pieza", 0, 0, 10).limits(0, 1e4),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9)},
                  .cook = setVelocity});
    registry.add(
        {.id = "rigid_bodies", .label = "Cuerpos rígidos", .category = category::simulate,
         .description = "Hace caer y chocar las piezas. Con resistencia, las piezas de una fractura siguen pegadas "
                        "hasta que un golpe las separa. Pulsa Reproducir para verlo.",
         .inputs = {{"Piezas"}, {"Obstáculos", true}},
         .params = {ParamSpec::real("strength", "Resistencia", 0, 0, 100).limits(0, 1e6)
                        .tip("Golpe que aguantan las uniones entre piezas. Con 0 están sueltas desde el principio."),
                    ParamSpec::real("spread", "Propagación", 0.5, 0, 1).limits(0, 0.98)
                        .tip("Cuánto del golpe pasa de cada pieza a las vecinas. Un valor alto rompe más lejos."),
                    ParamSpec::boolean("anchor", "Sujetar al suelo", false)
                        .tip("Las piezas que tocan el suelo al empezar no se mueven, como los cimientos de un muro."),
                    ParamSpec::boolean("ground", "Suelo", true),
                    ParamSpec::real("ground_height", "Altura del suelo", 0, -5, 5),
                    ParamSpec::vector("gravity", "Gravedad", Vec3(0, -9.81f, 0), -20, 20).limits(-1000, 1000),
                    ParamSpec::real("density", "Densidad (kg/m³)", 1000, 100, 8000).limits(1, 1e5),
                    ParamSpec::real("friction", "Rozamiento", 0.6, 0, 1).limits(0, 10),
                    ParamSpec::real("bounce", "Rebote", 0.1, 0, 1).limits(0, 1),
                    ParamSpec::integer("start_frame", "Empieza en el fotograma", 1, 1, 100).limits(1, 1e6),
                    ParamSpec::integer("substeps", "Precisión", 4, 1, 20).limits(1, 100)
                        .tip("Pasos de cálculo por fotograma. Súbelo si algo atraviesa lo que no debe.")},
         .simulate = [](CookContext& c) { return std::make_unique<RigidSimulation>(c); }});
}

}  // namespace ff::nodes
