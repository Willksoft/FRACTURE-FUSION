#include "physics/rigid_world.h"

#include "ff/mesh_ops.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <numeric>
#include <thread>

namespace ff {
namespace {

namespace Layer {
constexpr JPH::ObjectLayer fixed = 0, moving = 1;
}

JPH::Vec3 toJolt(const Vec3& v) { return {v.x(), v.y(), v.z()}; }
JPH::Quat toJolt(const Eigen::Quaternionf& q) { return {q.x(), q.y(), q.z(), q.w()}; }
Vec3 fromJolt(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
Eigen::Quaternionf fromJolt(JPH::Quat q) { return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}; }

/// Hilos compartidos por todas las simulaciones. Viven tanto como el programa.
JPH::JobSystem& jobs() {
    static JPH::JobSystem* system = [] {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory;
        JPH::RegisterTypes();
        const int threads = std::clamp(int(std::thread::hardware_concurrency()) - 1, 1, 15);
        return new JPH::JobSystemThreadPool(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
    }();
    return *system;
}

struct BroadPhaseLayers final : JPH::BroadPhaseLayerInterface {
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(JPH::BroadPhaseLayer::Type(layer));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return ""; }
#endif
};
struct LayerVsBroadPhase final : JPH::ObjectVsBroadPhaseLayerFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
        return a == Layer::moving || JPH::BroadPhaseLayer::Type(b) == Layer::moving;
    }
};
struct LayerPairs final : JPH::ObjectLayerPairFilter {
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == Layer::moving || b == Layer::moving;
    }
};

}  // namespace

struct RigidWorld::Impl final : JPH::ContactListener {
    static constexpr JPH::uint64 kNoGroup = ~JPH::uint64(0);

    /// Piezas que se mueven como una sola: un cuerpo de la simulación.
    struct Group {
        std::vector<int32_t> pieces;
        std::vector<Vec3> offsets;  ///< Centro de cada pieza respecto al cuerpo.
        JPH::BodyID body;
        bool fixed = false;
        bool glued = false;         ///< Le quedan uniones que se pueden romper.
        JPH::Vec3 velocity = JPH::Vec3::sZero(), spin = JPH::Vec3::sZero();  ///< Antes del paso en curso.
    };
    struct Hit {
        uint64_t group;
        int32_t piece;
        double impulse;
        bool operator<(const Hit& o) const {
            return std::tie(group, piece, impulse) < std::tie(o.group, o.piece, o.impulse);
        }
    };

    RigidSettings settings;
    std::vector<Piece> pieces;
    std::vector<JPH::RefConst<JPH::Shape>> shapes;
    std::vector<Bond> bonds;
    std::vector<std::vector<int32_t>> bondsOf;  ///< Uniones de cada pieza.
    std::vector<char> broken;
    std::vector<double> weakest;  ///< Impulso que rompe la unión más débil de cada pieza.

    BroadPhaseLayers broadPhase;
    LayerVsBroadPhase layerFilter;
    LayerPairs pairFilter;
    JPH::PhysicsSystem physics;
    JPH::TempAllocatorImplWithMallocFallback scratch{16 << 20};
    std::map<uint64_t, Group> groups;  ///< Con orden fijo, para que el resultado se repita.
    uint64_t nextGroup = 0;
    JPH::BodyID obstacle;

    std::mutex mutex;
    std::vector<Hit> hits;

    double capacity(const Bond& b) const { return settings.strength * 1000 * b.area; }

    void updateWeakest(int32_t piece) {
        double w = std::numeric_limits<double>::max();
        for (int32_t b : bondsOf[size_t(piece)])
            if (!broken[size_t(b)]) w = std::min(w, capacity(bonds[size_t(b)]));
        weakest[size_t(piece)] = w;
    }

    static JPH::RefConst<JPH::Shape> makeShape(const Piece& piece, float density) {
        JPH::Array<JPH::Vec3> points;
        Bounds bounds;
        for (const Vec3& p : piece.hull) {
            points.push_back(toJolt(p));
            bounds.expand(p);
        }
        const float thickness = bounds.size().minCoeff();
        JPH::ConvexHullShapeSettings hull(points, std::min(0.02f, thickness * 0.05f));
        hull.mHullTolerance = std::min(1e-3f, bounds.diagonal() * 1e-3f);
        hull.mDensity = density;
        if (thickness > 1e-5f)
            if (auto result = hull.Create(); result.IsValid()) return result.Get();
        // Una pieza demasiado fina para tener volumen se trata como una caja.
        const Vec3 half = (bounds.size() * 0.5f).cwiseMax(std::max(bounds.diagonal() * 0.005f, 1e-4f));
        auto* box = new JPH::BoxShape(toJolt(half), 0.0f);
        box->SetDensity(density);
        return box;
    }

    void addGroup(std::vector<int32_t> members, const std::vector<PieceState>& where, JPH::Quat rotation, bool wake) {
        Group g;
        std::sort(members.begin(), members.end());
        const Vec3 origin = where[size_t(members[0])].position;
        const Eigen::Quaternionf back = fromJolt(rotation).conjugate();
        double mass = 0;
        Vec3d momentum = Vec3d::Zero();
        JPH::StaticCompoundShapeSettings compound;
        for (int32_t p : members) {
            g.offsets.push_back(back * (where[size_t(p)].position - origin));
            g.fixed = g.fixed || pieces[size_t(p)].anchored;
            g.glued = g.glued || weakest[size_t(p)] < std::numeric_limits<double>::max();
            compound.AddShape(toJolt(g.offsets.back()), JPH::Quat::sIdentity(), shapes[size_t(p)], uint32_t(p));
            const double m = shapes[size_t(p)]->GetMassProperties().mMass;
            mass += m;
            momentum += m * where[size_t(p)].velocity.cast<double>();
        }
        JPH::RefConst<JPH::Shape> shape = shapes[size_t(members[0])];
        if (members.size() > 1) shape = compound.Create(scratch).Get();
        g.pieces = std::move(members);

        JPH::BodyCreationSettings body(shape, toJolt(origin), rotation,
                                       g.fixed ? JPH::EMotionType::Static : JPH::EMotionType::Dynamic,
                                       g.fixed ? Layer::fixed : Layer::moving);
        body.mUserData = nextGroup;
        body.mFriction = settings.friction;
        body.mRestitution = settings.bounce;
        body.mAngularDamping = 0.1f;
        body.mMaxLinearVelocity = 5000;
        body.mMotionQuality = JPH::EMotionQuality::LinearCast;
        if (!g.fixed) {
            // Todas las piezas de un grupo giran a la vez, así que comparten el giro.
            body.mAngularVelocity = toJolt(where[size_t(g.pieces[0])].spin);
            body.mLinearVelocity = toJolt(Vec3((momentum / std::max(mass, 1e-9)).cast<float>()));
        }
        g.body = physics.GetBodyInterface().CreateAndAddBody(
            body, wake && !g.fixed ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        groups.emplace(nextGroup++, std::move(g));
    }

    std::vector<std::vector<int32_t>> connected(const std::vector<int32_t>& members) const {
        std::map<int32_t, int32_t> root;
        for (int32_t p : members) root[p] = p;
        const auto find = [&](int32_t p) {
            while (root[p] != p) p = root[p] = root[root[p]];
            return p;
        };
        for (int32_t p : members)
            for (int32_t b : bondsOf[size_t(p)])
                if (!broken[size_t(b)]) {
                    const int32_t x = find(bonds[size_t(b)].a), y = find(bonds[size_t(b)].b);
                    root[std::max(x, y)] = std::min(x, y);
                }
        std::map<int32_t, std::vector<int32_t>> parts;
        for (int32_t p : members) parts[find(p)].push_back(p);
        std::vector<std::vector<int32_t>> result;
        for (auto& [r, part] : parts) result.push_back(std::move(part));
        return result;
    }

    // --- Contactos. Se llama desde varios hilos a la vez ---------------------

    int32_t pieceAt(const JPH::Body& body, JPH::SubShapeID id) const {
        if (body.GetShape()->GetSubType() != JPH::EShapeSubType::StaticCompound) return -1;
        const auto* compound = static_cast<const JPH::StaticCompoundShape*>(body.GetShape());
        JPH::SubShapeID rest;
        return int32_t(compound->GetCompoundUserData(compound->GetSubShapeIndexFromID(id, rest)));
    }

    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold,
                        JPH::ContactSettings& contact) override {
        const std::array<int32_t, 2> piece{pieceAt(a, manifold.mSubShapeID1), pieceAt(b, manifold.mSubShapeID2)};
        const auto fragile = [&](int32_t p) { return p >= 0 && weakest[size_t(p)] < std::numeric_limits<double>::max(); };
        if (!fragile(piece[0]) && !fragile(piece[1])) return;
        JPH::CollisionEstimationResult estimate;
        JPH::EstimateCollisionResponse(a, b, manifold, estimate, contact.mCombinedFriction, contact.mCombinedRestitution);
        double impulse = 0;
        for (const auto& i : estimate.mImpulses) impulse += double(i.mContactImpulse);
        const std::array<const JPH::Body*, 2> bodies{&a, &b};
        for (size_t k = 0; k < 2; ++k) {
            if (!fragile(piece[k]) || impulse <= weakest[size_t(piece[k])]) continue;
            // La unión cede: lo que golpea sigue su camino y chocará en el paso
            // siguiente solo con las piezas que se han soltado.
            if (bodies[1 - k]->IsDynamic()) contact.mIsSensor = true;
            const std::lock_guard lock(mutex);
            hits.push_back({bodies[k]->GetUserData(), piece[k], impulse});
        }
    }

    // --- Rotura --------------------------------------------------------------

    void breakBonds() {
        std::sort(hits.begin(), hits.end());
        std::map<int32_t, double> load;  // impulso que llega a cada unión en este paso
        std::map<uint64_t, bool> touched;
        for (const Hit& hit : hits) {
            touched[hit.group] = true;
            std::map<int32_t, char> seen{{hit.piece, 1}};
            std::vector<int32_t> ring{hit.piece}, next;
            for (double force = hit.impulse; !ring.empty() && force > hit.impulse * 1e-3; force *= settings.spread) {
                next.clear();
                for (int32_t p : ring)
                    for (int32_t b : bondsOf[size_t(p)]) {
                        if (broken[size_t(b)]) continue;
                        load[b] += force;
                        const int32_t other = bonds[size_t(b)].a == p ? bonds[size_t(b)].b : bonds[size_t(b)].a;
                        if (seen.emplace(other, 1).second) next.push_back(other);
                    }
                ring.swap(next);
            }
        }
        hits.clear();
        for (const auto& [b, force] : load)
            if (force > capacity(bonds[size_t(b)])) broken[size_t(b)] = 1;

        auto& interface = physics.GetBodyInterface();
        for (const auto& [id, unused] : touched) {
            const auto it = groups.find(id);
            if (it == groups.end()) continue;
            for (int32_t p : it->second.pieces) updateWeakest(p);
            auto parts = connected(it->second.pieces);
            if (parts.size() < 2) continue;
            const Group old = std::move(it->second);
            groups.erase(it);
            std::vector<PieceState> where(pieces.size());
            readGroup(old, where);
            // El choque se calculó como si el grupo fuera entero: se deshace su
            // efecto, y cada trozo sigue con la velocidad que llevaba.
            if (!old.fixed) {
                const Vec3 center = fromJolt(JPH::Vec3(interface.GetCenterOfMassPosition(old.body)));
                for (int32_t p : old.pieces) {
                    where[size_t(p)].spin = fromJolt(old.spin);
                    where[size_t(p)].velocity = fromJolt(old.velocity) +
                                                fromJolt(old.spin).cross(where[size_t(p)].position - center);
                }
            }
            const JPH::Quat rotation = interface.GetRotation(old.body);
            interface.RemoveBody(old.body);
            interface.DestroyBody(old.body);
            for (auto& part : parts) addGroup(std::move(part), where, rotation, true);
        }
    }

    void readGroup(const Group& g, std::vector<PieceState>& out) const {
        const auto& interface = physics.GetBodyInterface();
        JPH::RVec3 position;
        JPH::Quat rotation;
        interface.GetPositionAndRotation(g.body, position, rotation);
        const Vec3 origin = fromJolt(JPH::Vec3(position));
        const Eigen::Quaternionf turn = fromJolt(rotation);
        for (size_t i = 0; i < g.pieces.size(); ++i) {
            PieceState& s = out[size_t(g.pieces[i])];
            s.position = origin + turn * g.offsets[i];
            s.rotation = turn;
            if (!g.fixed) {
                s.velocity = fromJolt(interface.GetPointVelocity(g.body, JPH::RVec3(toJolt(s.position))));
                s.spin = fromJolt(interface.GetAngularVelocity(g.body));
            }
        }
    }
};

RigidWorld::RigidWorld(std::vector<Piece> pieces, std::vector<Bond> bonds, const Geometry* obstacle,
                       const RigidSettings& settings) {
    jobs();  // prepara la biblioteca antes de crear nada suyo
    impl_ = std::make_unique<Impl>();
    Impl& w = *impl_;
    w.settings = settings;
    w.pieces = std::move(pieces);
    if (settings.strength > 0) w.bonds = std::move(bonds);
    const auto count = w.pieces.size();
    w.bondsOf.resize(count);
    w.broken.assign(w.bonds.size(), 0);
    for (size_t i = 0; i < w.bonds.size(); ++i)
        for (int32_t p : {w.bonds[i].a, w.bonds[i].b}) w.bondsOf[size_t(p)].push_back(int32_t(i));
    w.weakest.resize(count);
    for (size_t i = 0; i < count; ++i) w.updateWeakest(int32_t(i));

    const auto bodies = JPH::uint(count + 16);
    w.physics.Init(bodies, 0, std::max(bodies * 16, 4096u), std::max(bodies * 16, 4096u), w.broadPhase, w.layerFilter,
                   w.pairFilter);
    w.physics.SetGravity(toJolt(settings.gravity));
    w.physics.SetContactListener(&w);
    auto& interface = w.physics.GetBodyInterface();
    if (settings.ground) {
        JPH::BodyCreationSettings ground(new JPH::BoxShape(JPH::Vec3(2000, 50, 2000)),
                                         JPH::RVec3(0, settings.groundHeight - 50, 0), JPH::Quat::sIdentity(),
                                         JPH::EMotionType::Static, Layer::fixed);
        ground.mUserData = Impl::kNoGroup;
        ground.mFriction = settings.friction;
        ground.mRestitution = settings.bounce;
        interface.CreateAndAddBody(ground, JPH::EActivation::DontActivate);
    }
    if (obstacle) {
        const TriMesh mesh = triangulate(*obstacle);
        JPH::VertexList vertices;
        for (const Vec3& p : obstacle->positions()) vertices.push_back({p.x(), p.y(), p.z()});
        JPH::IndexedTriangleList triangles;
        for (const auto& t : mesh.tris) triangles.push_back({uint32_t(t[0]), uint32_t(t[1]), uint32_t(t[2])});
        JPH::MeshShapeSettings shape(std::move(vertices), std::move(triangles));
        if (const auto result = shape.Create(); !mesh.tris.empty() && result.IsValid()) {
            JPH::BodyCreationSettings body(result.Get(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                           JPH::EMotionType::Kinematic, Layer::moving);
            body.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
            body.mMassPropertiesOverride.mMass = 1;
            body.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
            body.mUserData = Impl::kNoGroup;
            body.mFriction = settings.friction;
            body.mRestitution = settings.bounce;
            body.mMaxLinearVelocity = 5000;
            w.obstacle = interface.CreateAndAddBody(body, JPH::EActivation::DontActivate);
        }
    }

    std::vector<PieceState> where(count);
    std::vector<int32_t> all;
    for (size_t i = 0; i < count; ++i) {
        const Piece& p = w.pieces[i];
        w.shapes.push_back(p.hull.empty() ? nullptr : Impl::makeShape(p, settings.density));
        where[i].position = p.center;
        where[i].velocity = p.velocity;
        if (!p.hull.empty()) all.push_back(int32_t(i));
    }
    for (auto& part : w.connected(all)) w.addGroup(std::move(part), where, JPH::Quat::sIdentity(), true);
    w.physics.OptimizeBroadPhase();
}

RigidWorld::~RigidWorld() {
    auto& interface = impl_->physics.GetBodyInterface();
    JPH::BodyIDVector ids;
    impl_->physics.GetBodies(ids);
    for (JPH::BodyID id : ids) {
        interface.RemoveBody(id);
        interface.DestroyBody(id);
    }
}

float RigidWorld::mass(int32_t piece) const {
    const auto& shape = impl_->shapes[size_t(piece)];
    return shape ? shape->GetMassProperties().mMass : 0;
}

void RigidWorld::placeObstacle(const Eigen::Isometry3f& obstacle) {
    if (impl_->obstacle.IsInvalid()) return;
    impl_->physics.GetBodyInterface().SetPositionAndRotation(impl_->obstacle, JPH::RVec3(toJolt(Vec3(obstacle.translation()))),
                                                            toJolt(Eigen::Quaternionf(obstacle.rotation()).normalized()), JPH::EActivation::DontActivate);
}

void RigidWorld::step(double seconds, const Eigen::Isometry3f& obstacle, const Forces& forces) {
    Impl& w = *impl_;
    auto& interface = w.physics.GetBodyInterface();
    const auto dt = float(seconds / w.settings.substeps);
    Vec3 from = Vec3::Zero();
    Eigen::Quaternionf turn = Eigen::Quaternionf::Identity();
    if (!w.obstacle.IsInvalid()) {
        JPH::RVec3 p;
        JPH::Quat q;
        interface.GetPositionAndRotation(w.obstacle, p, q);
        from = fromJolt(JPH::Vec3(p));
        turn = fromJolt(q);
    }
    const Eigen::Quaternionf goal(obstacle.rotation());
    for (int i = 1; i <= w.settings.substeps; ++i) {
        if (!w.obstacle.IsInvalid()) {
            const float t = float(i) / float(w.settings.substeps);
            interface.MoveKinematic(w.obstacle, JPH::RVec3(toJolt(Vec3(from + (obstacle.translation() - from) * t))),
                                    toJolt(turn.slerp(t, goal).normalized()), dt);
        }
        if (forces) {
            std::vector<Push> pushes;
            forces(state(), pushes);
            std::vector<JPH::BodyID> bodyOf(w.pieces.size());
            for (const auto& [id, g] : w.groups)
                for (int32_t p : g.pieces)
                    if (!g.fixed) bodyOf[size_t(p)] = g.body;
            for (const Push& p : pushes)
                if (const JPH::BodyID body = bodyOf[size_t(p.piece)]; !body.IsInvalid())
                    interface.AddForce(body, toJolt(p.force), JPH::RVec3(toJolt(p.at)), JPH::EActivation::Activate);
        }
        for (auto& [id, g] : w.groups)
            if (g.glued && !g.fixed) interface.GetLinearAndAngularVelocity(g.body, g.velocity, g.spin);
        w.physics.Update(dt, 1, &w.scratch, &jobs());
        if (!w.hits.empty()) w.breakBonds();
    }
}

std::vector<PieceState> RigidWorld::state() const {
    std::vector<PieceState> result(impl_->pieces.size());
    for (size_t i = 0; i < result.size(); ++i) result[i].position = impl_->pieces[i].center;
    for (const auto& [id, g] : impl_->groups) impl_->readGroup(g, result);
    return result;
}

size_t RigidWorld::bondCount() const {
    return size_t(std::count(impl_->broken.begin(), impl_->broken.end(), 0));
}

}  // namespace ff
