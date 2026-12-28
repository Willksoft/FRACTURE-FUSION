#include "ff/volume.h"
#include "fluid/grid.h"
#include "nodes/nodes.h"
#include "noise.h"

namespace ff::nodes {
namespace {

using namespace fluid;

/// Lleva los valores de un campo a donde los mueve la velocidad. `offset` es la
/// posición, en celdas, del primer valor. Corrige el error del primer cálculo
/// para no perder detalle (método de MacCormack).
Field advect(const Field& f, const Velocity& v, const Vec3& offset, float cellsPerSpeed, bool emptyOutside) {
    const auto position = [&](int i, int j, int k) { return Vec3(Vec3(float(i), float(j), float(k)) + offset); };
    const auto trace = [&](const Vec3& p, float amount) {
        const Vec3 middle = p + v.at(p) * (amount / 2);
        return Vec3(p + v.at(middle) * amount - offset);
    };
    const auto outside = [&](const Vec3& q) {
        return q.x() < -0.5f || q.y() < -0.5f || q.z() < -0.5f || q.x() > float(f.nx) - 0.5f || q.y() > float(f.ny) - 0.5f ||
               q.z() > float(f.nz) - 0.5f;
    };
    Field first(f.nx, f.ny, f.nz), result(f.nx, f.ny, f.nz);
    forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
        const Vec3 q = trace(position(i, j, k), -cellsPerSpeed);
        first(i, j, k) = emptyOutside && outside(q) ? 0 : sample(f, q.x(), q.y(), q.z());
    });
    forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
        const Vec3 p = position(i, j, k), back = trace(p, -cellsPerSpeed), there = trace(p, cellsPerSpeed);
        const float guess = first(i, j, k);
        if (outside(back) || outside(there)) return void(result(i, j, k) = guess);
        const float fixed = guess + 0.5f * (f(i, j, k) - sample(first, there.x(), there.y(), there.z()));
        const int x = std::clamp(int(back.x()), 0, f.nx - 2), y = std::clamp(int(back.y()), 0, f.ny - 2),
                  z = std::clamp(int(back.z()), 0, f.nz - 2);
        float lo = f(x, y, z), hi = lo;
        for (int c = 1; c < 8; ++c) {
            const float n = f(x + (c & 1), y + (c >> 1 & 1), z + (c >> 2));
            lo = std::min(lo, n);
            hi = std::max(hi, n);
        }
        result(i, j, k) = std::clamp(fixed, lo, hi);
    });
    return result;
}

class GasSimulation : public Simulation {
public:
    explicit GasSimulation(CookContext& c)
        : domain_(Domain::make(c.getVec3("center"), c.getVec3("size"), c.getInt("resolution"))), velocity_(domain_),
          density_(domain_.nx, domain_.ny, domain_.nz), heat_(density_), cells_(domain_.nx + 2, domain_.ny + 2, domain_.nz + 2) {
        if (double(domain_.nx) * domain_.ny * domain_.nz > 40e6)
            throw CookError("La rejilla es demasiado grande. Baja la resolución");
        emit(c, 1);
        const Bounds source = c.input(0).bounds();
        if (std::none_of(density_.data.begin(), density_.data.end(), [](float d) { return d > 0; }) && source.valid() &&
            c.getInt("start_frame") <= 1 && c.input(0).pointCount() > 0) {
            const Vec3 corner = domain_.origin + Vec3(float(domain_.nx), float(domain_.ny), float(domain_.nz)) * domain_.h;
            if ((source.min.array() > corner.array()).any() || (source.max.array() < domain_.origin.array()).any())
                c.warn("El origen queda fuera de la caja del humo. Mueve la caja o hazla más grande");
        }
        store(c);
    }

    void step(CookContext& c) override {
        const auto dt = float(c.frameSeconds());
        const int parts = std::clamp(int(std::ceil(velocity_.maximum() * dt / domain_.h / 4)), 1, 6);
        prepareSolids(c);
        for (int i = 0; i < parts; ++i) advance(c, dt / float(parts));
        store(c);
    }

    Geometry result(CookContext& c) const override {
        Geometry g;
        if (const auto& v = frames_.at(size_t(c.frame() - 1))) {
            auto shown = std::make_shared<Volume>(*v);
            shown->opacity = float(c.getFloat("opacity"));
            shown->color = c.getVec3("color").cwiseMax(0.f).cwiseMin(1.f);
            g.volumes.push_back(std::move(shown));
        }
        return g;
    }

    size_t byteSize() const override { return bytes_ + density_.data.size() * 8 * sizeof(float); }

private:
    void prepareSolids(CookContext& c) {
        const bool ground = c.getBool("ground");
        cells_.fill(kFluid);
        for (int k = 0; k < cells_.nz; ++k)
            for (int j = 0; j < cells_.ny; ++j)
                for (int i = 0; i < cells_.nx; ++i)
                    if (i == 0 || j == 0 || k == 0 || i == cells_.nx - 1 || j == cells_.ny - 1 || k == cells_.nz - 1)
                        cells_(i, j, k) = ground && j == 0 ? kSolid : kAir;
        solidVelocity_ = Grid<Vec3>(domain_.nx, domain_.ny, domain_.nz, Vec3::Zero());
        if (!c.hasInput(1) || c.input(1).primCount() == 0) return;
        const auto solid = voxelize(c.input(1), domain_);
        solidVelocity_ = velocityOf(c.input(1), domain_, solid);
        forEachCell(domain_.nx, domain_.ny, domain_.nz, [&](int i, int j, int k) {
            if (solid(i, j, k)) cells_(i + 1, j + 1, k + 1) = kSolid;
        });
    }

    void emit(CookContext& c, float dt) {
        const int first = c.getInt("start_frame"), last = first + c.getInt("duration") - 1;
        if (c.frame() < first || c.frame() > last || c.input(0).pointCount() == 0) return;
        const auto source = voxelize(c.input(0), domain_);
        const auto smoke = float(c.getFloat("smoke")), fire = float(c.getFloat("fire"));
        const auto uneven = float(c.getFloat("uneven"));
        const Vec3 push = c.getVec3("velocity");
        const auto moving = velocityOf(c.input(0), domain_, source);
        const double time = c.seconds();
        const float mix = std::min(dt * 12, 1.f);
        forEachCell(domain_.nx, domain_.ny, domain_.nz, [&](int i, int j, int k) {
            if (!source(i, j, k)) return;
            const Vec3d at = Vec3d(i, j, k) * (6.0 / std::max({domain_.nx, domain_.ny, domain_.nz}) * 4);
            const auto noise = float(fractalNoise(at + Vec3d(0, -time * 3, time), 3, 5)) * 1.6f;
            const float amount = std::clamp(1 + uneven * (noise - 0.4f), 0.f, 1.5f);
            float& d = density_(i, j, k);
            float& t = heat_(i, j, k);
            d = std::max(d, d + (smoke * amount - d) * mix);
            t = std::max(t, t + (std::min(fire * amount, 1.f) - t) * mix);
            const Vec3 v = push + moving(i, j, k);
            for (int a = 0; a < 3; ++a)
                for (int s = 0; s < 2; ++s) {
                    float& face = velocity_.axis[size_t(a)](i + (a == 0) * s, j + (a == 1) * s, k + (a == 2) * s);
                    if (v[a] != 0) face += (v[a] - face) * mix;
                }
        });
    }

    void blockSolids() {
        for (int a = 0; a < 3; ++a) {
            Field& f = velocity_.axis[size_t(a)];
            const int dx = a == 0, dy = a == 1, dz = a == 2;
            forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
                const bool here = cells_(i + 1, j + 1, k + 1) == kSolid, before = cells_(i + 1 - dx, j + 1 - dy, k + 1 - dz) == kSolid;
                if (!here && !before) return;
                float v = 0;
                if (here && domain_.holds(i, j, k)) v = solidVelocity_(i, j, k)[a];
                else if (before && domain_.holds(i - dx, j - dy, k - dz)) v = solidVelocity_(i - dx, j - dy, k - dz)[a];
                f(i, j, k) = v;
            });
        }
    }

    void swirl(float strength, float dt) {
        // Devuelve a los remolinos la fuerza que pierden en la rejilla.
        const int nx = domain_.nx, ny = domain_.ny, nz = domain_.nz;
        Grid<Vec3> center(nx, ny, nz, Vec3::Zero()), curl(center), force(center);
        forEachCell(nx, ny, nz, [&](int i, int j, int k) {
            const auto& v = velocity_.axis;
            center(i, j, k) = Vec3(v[0](i, j, k) + v[0](i + 1, j, k), v[1](i, j, k) + v[1](i, j + 1, k), v[2](i, j, k) + v[2](i, j, k + 1)) / 2;
        });
        const auto inside = [&](int i, int j, int k) { return i > 0 && j > 0 && k > 0 && i < nx - 1 && j < ny - 1 && k < nz - 1; };
        forEachCell(nx, ny, nz, [&](int i, int j, int k) {
            if (!inside(i, j, k)) return;
            const Vec3 x = center(i + 1, j, k) - center(i - 1, j, k), y = center(i, j + 1, k) - center(i, j - 1, k),
                       z = center(i, j, k + 1) - center(i, j, k - 1);
            curl(i, j, k) = Vec3(y.z() - z.y(), z.x() - x.z(), x.y() - y.x()) / 2;
        });
        forEachCell(nx, ny, nz, [&](int i, int j, int k) {
            if (!inside(i, j, k)) return;
            const Vec3 slope(curl(i + 1, j, k).norm() - curl(i - 1, j, k).norm(), curl(i, j + 1, k).norm() - curl(i, j - 1, k).norm(),
                             curl(i, j, k + 1).norm() - curl(i, j, k - 1).norm());
            const float length = slope.norm();
            if (length > 1e-6f) force(i, j, k) = (slope / length).cross(curl(i, j, k)) * (strength * dt / domain_.h);
        });
        for (int a = 0; a < 3; ++a) {
            Field& f = velocity_.axis[size_t(a)];
            const int dx = a == 0, dy = a == 1, dz = a == 2;
            forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
                if (domain_.holds(i, j, k) && domain_.holds(i - dx, j - dy, k - dz))
                    f(i, j, k) += (force(i, j, k)[a] + force(i - dx, j - dy, k - dz)[a]) / 2;
            });
        }
    }

    void advance(CookContext& c, float dt) {
        emit(c, dt);
        const auto rise = float(c.getFloat("rise")), weight = float(c.getFloat("weight"));
        const Vec3 wind = c.getVec3("wind");
        for (int a = 0; a < 3; ++a) {
            Field& f = velocity_.axis[size_t(a)];
            const int dx = a == 0, dy = a == 1, dz = a == 2;
            forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
                const int x = std::min(i, domain_.nx - 1), y = std::min(j, domain_.ny - 1), z = std::min(k, domain_.nz - 1);
                const int px = std::max(i - dx, 0), py = std::max(j - dy, 0), pz = std::max(k - dz, 0);
                const float d = (density_(x, y, z) + density_(px, py, pz)) / 2, t = (heat_(x, y, z) + heat_(px, py, pz)) / 2;
                float& v = f(i, j, k);
                if (a == 1) v += (rise * (t + std::min(d, 1.f) * 0.25f) - weight * d) * dt;
                // El viento solo empuja donde hay algo que empujar.
                v += (wind[a] - v) * std::min(std::min(d + t, 1.f) * wind.norm() * 0.15f * dt, 1.f);
            });
        }
        if (const auto detail = float(c.getFloat("swirl")); detail > 0) swirl(detail, dt);
        blockSolids();
        const auto expansion = float(c.getFloat("expansion"));
        Field grow;
        if (expansion > 0) {
            grow = Field(domain_.nx, domain_.ny, domain_.nz);
            forEachCell(domain_.nx, domain_.ny, domain_.nz,
                        [&](int i, int j, int k) { grow(i, j, k) = expansion * heat_(i, j, k) * domain_.h; });
        }
        project(velocity_, cells_, expansion > 0 ? &grow : nullptr);

        const float move = dt / domain_.h;
        const Vec3 middle = Vec3::Constant(0.5f);
        density_ = advect(density_, velocity_, middle, move, true);
        heat_ = advect(heat_, velocity_, middle, move, true);
        Velocity next;
        for (int a = 0; a < 3; ++a) {
            Vec3 offset = middle;
            offset[a] = 0;
            next.axis[size_t(a)] = advect(velocity_.axis[size_t(a)], velocity_, offset, move, false);
        }
        velocity_ = std::move(next);

        const auto fade = float(std::exp(-c.getFloat("fade") * double(dt))), cooling = float(c.getFloat("cooling"));
        const auto soot = float(c.getFloat("soot"));
        forEachCell(domain_.nx, domain_.ny, domain_.nz, [&](int i, int j, int k) {
            float& d = density_(i, j, k);
            float& t = heat_(i, j, k);
            if (cells_(i + 1, j + 1, k + 1) == kSolid) return void(d = t = 0);
            const float burnt = std::min(t, cooling * dt * (0.15f + t * t * 1.2f));
            t -= burnt;
            d = d * fade + burnt * soot;
        });
    }

    void store(CookContext&) {
        // Solo se guarda la parte de la caja que tiene algo.
        const int n[3] = {domain_.nx, domain_.ny, domain_.nz};
        int lo[3] = {n[0], n[1], n[2]}, hi[3] = {-1, -1, -1};
        float most = 0;
        for (int k = 0; k < n[2]; ++k)
            for (int j = 0; j < n[1]; ++j)
                for (int i = 0; i < n[0]; ++i) {
                    if (density_(i, j, k) < 2e-3f && heat_(i, j, k) < 4e-3f) continue;
                    const int at[3] = {i, j, k};
                    for (int a = 0; a < 3; ++a) {
                        lo[a] = std::min(lo[a], at[a]);
                        hi[a] = std::max(hi[a], at[a]);
                    }
                    most = std::max(most, density_(i, j, k));
                }
        if (hi[0] < 0) {
            frames_.push_back(nullptr);
            return;
        }
        auto v = std::make_shared<Volume>();
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::max(lo[a] - 1, 0);
            hi[a] = std::min(hi[a] + 1, n[a] - 1);
            v->size[size_t(a)] = hi[a] - lo[a] + 1;
        }
        v->origin = domain_.toWorld(Vec3(float(lo[0]), float(lo[1]), float(lo[2])));
        v->voxel = domain_.h;
        v->densityScale = std::max(most, 1e-6f);
        v->density.resize(size_t(v->size[0]) * size_t(v->size[1]) * size_t(v->size[2]));
        v->heat.resize(v->density.size());
        forEachCell(v->size[0], v->size[1], v->size[2], [&](int i, int j, int k) {
            const float d = density_(lo[0] + i, lo[1] + j, lo[2] + k), t = heat_(lo[0] + i, lo[1] + j, lo[2] + k);
            v->density[v->index(i, j, k)] = uint16_t(std::lround(std::clamp(d / v->densityScale, 0.f, 1.f) * 65535));
            v->heat[v->index(i, j, k)] = uint8_t(std::lround(std::clamp(t, 0.f, 1.f) * 255));
        });
        bytes_ += v->byteSize();
        frames_.push_back(std::move(v));
    }

    Domain domain_;
    Velocity velocity_;
    Field density_, heat_;
    Grid<uint8_t> cells_;
    Grid<Vec3> solidVelocity_;
    std::vector<std::shared_ptr<const Volume>> frames_;
    size_t bytes_ = 0;
};

}  // namespace

void registerGas(Registry& registry) {
    registry.add(
        {.id = "smoke", .label = "Humo y fuego", .category = category::simulate,
         .description = "Simula humo o llamas que salen de un objeto o de unas partículas y rodean los obstáculos. "
                        "Todo ocurre dentro de una caja; más resolución da más detalle y tarda más.",
         .inputs = {{"Origen"}, {"Obstáculos", true}},
         .params = {ParamSpec::integer("resolution", "Resolución", 64, 24, 160).limits(8, 256),
                    ParamSpec::vector("center", "Centro de la caja", Vec3(0, 3, 0), -10, 10),
                    ParamSpec::vector("size", "Tamaño de la caja", Vec3(4, 6, 4), 0.1, 20).limits(0.01, 1e4),
                    ParamSpec::real("smoke", "Humo", 1, 0, 3).limits(0, 100),
                    ParamSpec::real("fire", "Fuego", 0, 0, 1).limits(0, 1),
                    ParamSpec::integer("start_frame", "Empieza en el fotograma", 1, 1, 100).limits(1, 1e6),
                    ParamSpec::integer("duration", "Fotogramas emitiendo", 100000, 1, 200).limits(1, 1e6),
                    ParamSpec::vector("velocity", "Velocidad inicial", Vec3(0, 0.5f, 0), -20, 20),
                    ParamSpec::real("uneven", "Irregularidad", 0.7, 0, 1).limits(0, 3),
                    ParamSpec::real("rise", "Fuerza con que sube", 6, 0, 30).limits(-1000, 1000),
                    ParamSpec::real("weight", "Peso del humo", 0, 0, 10).limits(0, 1000)
                        .tip("Hace bajar el humo denso, como el polvo de un derrumbe."),
                    ParamSpec::real("swirl", "Remolinos", 0.25, 0, 1).limits(0, 5),
                    ParamSpec::real("fade", "Se disipa", 0.1, 0, 2).limits(0, 100),
                    ParamSpec::real("cooling", "Se enfría", 2, 0, 10).limits(0, 1000),
                    ParamSpec::real("soot", "Humo de la llama", 0.8, 0, 3).limits(0, 100),
                    ParamSpec::real("expansion", "Explosión", 0, 0, 20).limits(0, 1000)
                        .tip("El gas caliente se hincha y empuja lo que lo rodea."),
                    ParamSpec::vector("wind", "Viento", Vec3(0, 0, 0), -10, 10),
                    ParamSpec::boolean("ground", "Suelo en la base de la caja", true),
                    ParamSpec::real("opacity", "Opacidad", 8, 0, 40).limits(0, 1e4),
                    ParamSpec::vector("color", "Color del humo", Vec3(0.75f, 0.75f, 0.75f), 0, 1).limits(0, 1)},
         .simulate = [](CookContext& c) { return std::make_unique<GasSimulation>(c); }});
}

}  // namespace ff::nodes
