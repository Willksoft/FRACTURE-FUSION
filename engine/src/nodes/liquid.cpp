#include "fluid/grid.h"
#include "nodes/nodes.h"
#include "random.h"

#include <tbb/parallel_invoke.h>

namespace ff::nodes {
namespace {

using namespace fluid;

constexpr int kPerCell = 8;
constexpr size_t kMaxDrops = 6'000'000;

/// Líquido como partículas que se mueven con una rejilla de velocidades (FLIP).
class LiquidSimulation : public Simulation {
public:
    explicit LiquidSimulation(CookContext& c)
        : domain_(Domain::make(c.getVec3("center"), c.getVec3("size"), c.getInt("resolution"))), velocity_(domain_) {
        if (double(domain_.nx) * domain_.ny * domain_.nz > 40e6)
            throw CookError("La rejilla es demasiado grande. Baja la resolución");
        prepareSolids(c);
        fill(c);
        if (drops_.empty()) c.warn("El origen no tiene volumen dentro de la caja del líquido");
        store();
    }

    void step(CookContext& c) override {
        prepareSolids(c);
        if (c.getString("mode") == "tap" && c.frame() <= c.getInt("duration")) fill(c);
        float fastest = 0;
        for (const Vec3& v : speeds_) fastest = std::max(fastest, v.cwiseAbs().maxCoeff());
        const auto dt = float(c.frameSeconds());
        const Vec3 gravity = c.getVec3("gravity");
        fastest += gravity.norm() * dt;
        const int parts = std::clamp(int(std::ceil(fastest * dt / domain_.h / 2)), 1, 12);
        if (!drops_.empty())
            for (int i = 0; i < parts; ++i) advance(dt / float(parts), gravity, float(c.getFloat("splash")));
        store();
    }

    Geometry result(CookContext& c) const override {
        const auto& packed = frames_.at(size_t(c.frame() - 1));
        std::vector<Vec3> drops(packed.size());
        parallelFor(packed.size(), 4096, [&](size_t i) { drops[i] = unpack(packed[i]); });
        if (c.getString("output") == "points") {
            parallelFor(drops.size(), 4096, [&](size_t i) { drops[i] = domain_.toWorld(drops[i]); });
            Geometry g = Geometry::fromPoints(std::move(drops));
            g.points.edit<float>(attr::size).assign(g.pointCount(), domain_.h * 0.6f);
            return g;
        }
        return surface(drops, float(c.getFloat("detail")));
    }

    size_t byteSize() const override { return bytes_ + drops_.size() * 24; }

private:
    using Packed = std::array<uint16_t, 3>;
    Vec3 span() const { return Vec3(float(domain_.nx), float(domain_.ny), float(domain_.nz)); }
    Vec3 unpack(const Packed& p) const { return Vec3(p[0], p[1], p[2]).cwiseProduct(span()) / 65535.f; }

    void store() {
        std::vector<Packed> packed(drops_.size());
        const Vec3 scale = span().cwiseInverse() * 65535.f;
        parallelFor(drops_.size(), 4096, [&](size_t i) {
            for (int a = 0; a < 3; ++a) packed[i][size_t(a)] = uint16_t(std::clamp(drops_[i][a] * scale[a] + 0.5f, 0.f, 65535.f));
        });
        bytes_ += packed.size() * sizeof(Packed);
        frames_.push_back(std::move(packed));
    }

    void prepareSolids(CookContext& c) {
        solid_ = Grid<uint8_t>(domain_.nx, domain_.ny, domain_.nz);
        solidVelocity_ = Grid<Vec3>(domain_.nx, domain_.ny, domain_.nz, Vec3::Zero());
        walls_ = c.getBool("walls");
        if (!c.hasInput(1) || c.input(1).primCount() == 0) return;
        solid_ = voxelize(c.input(1), domain_);
        solidVelocity_ = velocityOf(c.input(1), domain_, solid_);
    }

    /// Llena de gotas las celdas del origen que tienen pocas.
    void fill(CookContext& c) {
        if (c.input(0).pointCount() == 0) return;
        const auto source = voxelize(c.input(0), domain_);
        const auto moving = velocityOf(c.input(0), domain_, source);
        const Vec3 push = c.getVec3("velocity");
        Grid<uint8_t> count(domain_.nx, domain_.ny, domain_.nz);
        for (const Vec3& p : drops_)
            if (uint8_t& n = count(int(p.x()), int(p.y()), int(p.z())); n < 255) ++n;
        for (int k = 0; k < domain_.nz; ++k)
            for (int j = 0; j < domain_.ny; ++j)
                for (int i = 0; i < domain_.nx; ++i) {
                    if (!source(i, j, k) || solid_(i, j, k)) continue;
                    Random random(uint64_t(c.frame()), source.index(i, j, k));
                    for (int n = count(i, j, k); n < kPerCell; ++n) {
                        // Una gota en cada octavo de la celda.
                        const Vec3 corner(float(n & 1), float(n >> 1 & 1), float(n >> 2 & 1));
                        Vec3 p;
                        for (int a = 0; a < 3; ++a) p[a] = (corner[a] + 0.1f + 0.8f * float(random.unit())) / 2;
                        drops_.push_back(Vec3(float(i), float(j), float(k)) + p);
                        speeds_.push_back(push + moving(i, j, k));
                    }
                }
        if (drops_.size() > kMaxDrops) throw CookError("Hay demasiado líquido para esta resolución. Bájala o reduce el origen");
    }

    bool blocked(const Vec3& p) const {
        return domain_.holds(int(std::floor(p.x())), int(std::floor(p.y())), int(std::floor(p.z()))) &&
               solid_(int(p.x()), int(p.y()), int(p.z()));
    }

    void advance(float dt, const Vec3& gravity, float splash) {
        for (Vec3& v : speeds_) v += gravity * dt;

        // De las gotas a la rejilla. Cada eje en su hilo, y las gotas siempre en
        // el mismo orden: el resultado se repite.
        std::array<Field, 3> weight{velocity_.axis[0], velocity_.axis[1], velocity_.axis[2]};
        const auto gather = [&](int a) {
            Field &f = velocity_.axis[size_t(a)], &w = weight[size_t(a)];
            f.fill(0);
            w.fill(0);
            Vec3 offset = Vec3::Constant(0.5f);
            offset[a] = 0;
            for (size_t n = 0; n < drops_.size(); ++n) {
                const Vec3 p = drops_[n] - offset;
                const int i = int(std::floor(p.x())), j = int(std::floor(p.y())), k = int(std::floor(p.z()));
                const Vec3 t = p - Vec3(float(i), float(j), float(k));
                for (int q = 0; q < 8; ++q) {
                    const int x = i + (q & 1), y = j + (q >> 1 & 1), z = k + (q >> 2);
                    if (x < 0 || y < 0 || z < 0 || x >= f.nx || y >= f.ny || z >= f.nz) continue;
                    const float s = (q & 1 ? t.x() : 1 - t.x()) * (q >> 1 & 1 ? t.y() : 1 - t.y()) * (q >> 2 ? t.z() : 1 - t.z());
                    f(x, y, z) += s * speeds_[n][a];
                    w(x, y, z) += s;
                }
            }
            for (size_t n = 0; n < f.data.size(); ++n)
                if (w.data[n] > 0) f.data[n] /= w.data[n];
        };
        tbb::parallel_invoke([&] { gather(0); }, [&] { gather(1); }, [&] { gather(2); });
        const Velocity before = velocity_;

        Grid<uint8_t> cells(domain_.nx + 2, domain_.ny + 2, domain_.nz + 2, kAir);
        Grid<int> count(domain_.nx, domain_.ny, domain_.nz);
        for (const Vec3& p : drops_) ++count(int(p.x()), int(p.y()), int(p.z()));
        for (int k = 0; k < cells.nz; ++k)
            for (int j = 0; j < cells.ny; ++j)
                for (int i = 0; i < cells.nx; ++i) {
                    if (domain_.holds(i - 1, j - 1, k - 1))
                        cells(i, j, k) = solid_(i - 1, j - 1, k - 1) ? kSolid : count(i - 1, j - 1, k - 1) ? kFluid : kAir;
                    else if ((walls_ && j <= domain_.ny) || j == 0)
                        cells(i, j, k) = kSolid;  // arriba no: el agua se quedaría pegada al techo
                }
        for (int a = 0; a < 3; ++a) {
            Field& f = velocity_.axis[size_t(a)];
            const int dx = a == 0, dy = a == 1, dz = a == 2;
            forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
                const bool here = cells(i + 1, j + 1, k + 1) == kSolid, prev = cells(i + 1 - dx, j + 1 - dy, k + 1 - dz) == kSolid;
                if (!here && !prev) return;
                float v = 0;
                if (here && domain_.holds(i, j, k)) v = solidVelocity_(i, j, k)[a];
                else if (prev && domain_.holds(i - dx, j - dy, k - dz)) v = solidVelocity_(i - dx, j - dy, k - dz)[a];
                f(i, j, k) = v;
            });
        }
        // Donde se han apelotonado las gotas, el líquido se abre un poco; así no pierde volumen.
        Field spread(domain_.nx, domain_.ny, domain_.nz);
        forEachCell(domain_.nx, domain_.ny, domain_.nz, [&](int i, int j, int k) {
            // Se mira la media de alrededor: que una celda suelta tenga más gotas es normal.
            int drops = 0, room = 0;
            for (int z = k - 1; z <= k + 1; ++z)
                for (int y = j - 1; y <= j + 1; ++y)
                    for (int x = i - 1; x <= i + 1; ++x)
                        if (domain_.holds(x, y, z) && !solid_(x, y, z)) {
                            drops += count(x, y, z);
                            ++room;
                        }
            const float extra = float(drops) / float(std::max(room, 1) * kPerCell) - 1;
            if (extra > 0) spread(i, j, k) = std::min(extra, 1.f) * 0.15f * domain_.h / dt;
        });
        project(velocity_, cells, &spread);
        extend(cells);

        // De la rejilla a las gotas: se suma lo que ha cambiado, para conservar la energía.
        parallelFor(drops_.size(), 1024, [&](size_t n) {
            const Vec3 now = velocity_.at(drops_[n]), change = now - before.at(drops_[n]);
            Vec3& v = speeds_[n];
            v = now * (1 - splash) + (v + change) * splash;
            move(n, dt);
        });
        if (!walls_) {  // sin paredes, lo que sale de la caja se pierde
            size_t kept = 0;
            for (size_t n = 0; n < drops_.size(); ++n) {
                const Vec3& p = drops_[n];
                if (p.x() <= 0.02f || p.z() <= 0.02f || p.x() >= float(domain_.nx) - 0.02f || p.z() >= float(domain_.nz) - 0.02f) continue;
                drops_[kept] = p;
                speeds_[kept++] = speeds_[n];
            }
            drops_.resize(kept);
            speeds_.resize(kept);
        }
    }

    void move(size_t n, float dt) {
        const float scale = dt / domain_.h;
        const Vec3 from = drops_[n];
        const Vec3 middle = from + velocity_.at(from) * (scale / 2);
        Vec3 to = from + velocity_.at(middle) * scale;
        const auto keepInside = [&](Vec3& p) {
            for (int a = 0; a < 3; ++a) {
                const float limit = span()[a] - 0.01f;
                if (p[a] < 0.01f || p[a] > limit) {
                    p[a] = std::clamp(p[a], 0.01f, limit);
                    if (walls_ || a == 1) speeds_[n][a] = 0;
                }
            }
        };
        keepInside(to);
        if (blocked(to)) {
            // Resbala por los ejes que siguen libres.
            Vec3 slide = from;
            for (int a = 0; a < 3; ++a) {
                Vec3 attempt = slide;
                attempt[a] = to[a];
                if (!blocked(attempt)) slide = attempt;
                else speeds_[n][a] = solidVelocity_(int(attempt.x()), int(attempt.y()), int(attempt.z()))[a];
            }
            to = slide;
            if (blocked(to)) to = nearestFree(to);
            keepInside(to);
        }
        drops_[n] = to;
    }

    /// Un obstáculo en movimiento puede tragarse una gota: sale por lo más cerca.
    Vec3 nearestFree(const Vec3& p) const {
        const int i = int(p.x()), j = int(p.y()), k = int(p.z());
        for (int r = 1; r <= 4; ++r) {
            float best = std::numeric_limits<float>::max();
            Vec3 result = p;
            for (int z = k - r; z <= k + r; ++z)
                for (int y = j - r; y <= j + r; ++y)
                    for (int x = i - r; x <= i + r; ++x) {
                        if (!domain_.holds(x, y, z) || solid_(x, y, z)) continue;
                        const Vec3 q(std::clamp(p.x(), float(x) + 0.05f, float(x) + 0.95f), std::clamp(p.y(), float(y) + 0.05f, float(y) + 0.95f),
                                     std::clamp(p.z(), float(z) + 0.05f, float(z) + 0.95f));
                        if (const float d = (q - p).squaredNorm(); d < best) {
                            best = d;
                            result = q;
                        }
                    }
            if (best < std::numeric_limits<float>::max()) return result;
        }
        return p;
    }

    /// Prolonga la velocidad del líquido unas celdas hacia el aire.
    void extend(const Grid<uint8_t>& cells) {
        for (int a = 0; a < 3; ++a) {
            Field& f = velocity_.axis[size_t(a)];
            const int dx = a == 0, dy = a == 1, dz = a == 2;
            Grid<uint8_t> known(f.nx, f.ny, f.nz);
            forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
                known(i, j, k) = cells(i + 1, j + 1, k + 1) == kFluid || cells(i + 1 - dx, j + 1 - dy, k + 1 - dz) == kFluid;
                if (!known(i, j, k)) f(i, j, k) = 0;
            });
            for (int layer = 0; layer < 3; ++layer) {
                const Field old = f;
                const Grid<uint8_t> was = known;
                forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
                    if (was(i, j, k)) return;
                    float sum = 0;
                    int n = 0;
                    const auto look = [&](int x, int y, int z) {
                        if (x < 0 || y < 0 || z < 0 || x >= f.nx || y >= f.ny || z >= f.nz || !was(x, y, z)) return;
                        sum += old(x, y, z);
                        ++n;
                    };
                    look(i - 1, j, k), look(i + 1, j, k), look(i, j - 1, k), look(i, j + 1, k), look(i, j, k - 1), look(i, j, k + 1);
                    if (n == 0) return;
                    f(i, j, k) = sum / float(n);
                    known(i, j, k) = 1;
                });
            }
        }
    }

    /// Superficie que envuelve las gotas, a partir de la distancia a su centro local.
    Geometry surface(const std::vector<Vec3>& drops, float detail) const {
        if (drops.empty()) return {};
        const float spacing = 1 / detail, reach = 1.4f, radius = 0.62f;
        const int pad = int(std::ceil(reach * detail)) + 2;
        const auto nodes = [&](int cells) { return int(std::ceil(float(cells) * detail)) + 2 * pad + 1; };
        Field field(nodes(domain_.nx), nodes(domain_.ny), nodes(domain_.nz), 1);
        const auto plane = [&](const Vec3& p) { return int(p.z() * detail) + pad; };
        std::vector<uint32_t> start(size_t(field.nz) + 1, 0), order(drops.size());
        for (const Vec3& p : drops) ++start[size_t(plane(p)) + 1];
        for (size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
        {
            auto next = start;
            for (size_t i = 0; i < drops.size(); ++i) order[next[size_t(plane(drops[i]))]++] = uint32_t(i);
        }
        const int wide = int(std::ceil(reach * detail));
        parallelFor(size_t(field.nz), 1, [&](size_t layer) {
            const int k = int(layer);
            std::vector<float> weight(size_t(field.nx) * size_t(field.ny), 0);
            std::vector<Vec3> center(weight.size(), Vec3::Zero());
            const float z = float(k - pad) * spacing;
            for (int s = std::max(k - wide - 1, 0); s <= std::min(k + wide + 1, field.nz - 1); ++s)
                for (uint32_t o = start[size_t(s)]; o < start[size_t(s) + 1]; ++o) {
                    const Vec3& p = drops[order[o]];
                    const float dz = p.z() - z;
                    if (std::abs(dz) >= reach) continue;
                    const int ci = int(std::floor(p.x() * detail)) + pad, cj = int(std::floor(p.y() * detail)) + pad;
                    for (int j = cj - wide; j <= cj + wide + 1; ++j)
                        for (int i = ci - wide; i <= ci + wide + 1; ++i) {
                            const float dx = p.x() - float(i - pad) * spacing, dy = p.y() - float(j - pad) * spacing;
                            const float q = 1 - (dx * dx + dy * dy + dz * dz) / (reach * reach);
                            if (q <= 0) continue;
                            const float w = q * q * q;
                            const size_t n = size_t(i) + size_t(field.nx) * size_t(j);
                            weight[n] += w;
                            center[n] += p * w;
                        }
                }
            for (int j = 0; j < field.ny; ++j)
                for (int i = 0; i < field.nx; ++i) {
                    const size_t n = size_t(i) + size_t(field.nx) * size_t(j);
                    if (weight[n] <= 0) continue;
                    const Vec3 at(float(i - pad) * spacing, float(j - pad) * spacing, z);
                    field(i, j, k) = std::min((at - center[n] / weight[n]).norm() - radius, 1.f);
                }
        });
        // Un suavizado quita el granulado de las gotas.
        for (int pass = 0; pass < 2; ++pass) {
            const Field old = field;
            forEachCell(field.nx, field.ny, field.nz, [&](int i, int j, int k) {
                if (i == 0 || j == 0 || k == 0 || i == field.nx - 1 || j == field.ny - 1 || k == field.nz - 1) return;
                field(i, j, k) = old(i, j, k) * 0.4f + 0.1f * (old(i - 1, j, k) + old(i + 1, j, k) + old(i, j - 1, k) + old(i, j + 1, k) +
                                                              old(i, j, k - 1) + old(i, j, k + 1));
            });
        }
        return surfaceOf(field, domain_.toWorld(Vec3::Constant(-float(pad) * spacing)), spacing * domain_.h);
    }

    Domain domain_;
    Velocity velocity_;
    std::vector<Vec3> drops_, speeds_;  ///< Posición en celdas y velocidad en m/s.
    Grid<uint8_t> solid_;
    Grid<Vec3> solidVelocity_;
    bool walls_ = true;
    std::vector<std::vector<Packed>> frames_;
    size_t bytes_ = 0;
};

}  // namespace

void registerLiquid(Registry& registry) {
    registry.add(
        {.id = "liquid", .label = "Líquido", .category = category::simulate,
         .description = "Convierte un objeto en agua que cae, salpica y rodea los obstáculos dentro de una caja. "
                        "También sirve de grifo.",
         .inputs = {{"Origen"}, {"Obstáculos", true}},
         .params = {ParamSpec::integer("resolution", "Resolución", 48, 24, 128).limits(8, 256),
                    ParamSpec::vector("center", "Centro de la caja", Vec3(0, 1.5f, 0), -10, 10),
                    ParamSpec::vector("size", "Tamaño de la caja", Vec3(4, 3, 4), 0.1, 20).limits(0.01, 1e4),
                    ParamSpec::choice("mode", "Origen", {{"once", "Se llena una vez"}, {"tap", "Grifo abierto"}}),
                    ParamSpec::integer("duration", "Fotogramas con el grifo abierto", 100000, 1, 200).limits(1, 1e6),
                    ParamSpec::vector("velocity", "Velocidad inicial", Vec3(0, 0, 0), -20, 20),
                    ParamSpec::vector("gravity", "Gravedad", Vec3(0, -9.81f, 0), -20, 20).limits(-1000, 1000),
                    ParamSpec::real("splash", "Salpicadura", 0.96, 0, 1).limits(0, 1)
                        .tip("Con valores altos salta y salpica; con valores bajos es espeso y tranquilo."),
                    ParamSpec::boolean("walls", "Paredes en la caja", true),
                    ParamSpec::choice("output", "Mostrar", {{"surface", "Superficie"}, {"points", "Gotas"}}),
                    ParamSpec::real("detail", "Detalle de la superficie", 1.5, 0.5, 3).limits(0.5, 4)},
         .simulate = [](CookContext& c) { return std::make_unique<LiquidSimulation>(c); }});
}

}  // namespace ff::nodes
