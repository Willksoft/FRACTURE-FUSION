// Cálculo de la presión: gradiente conjugado con un ciclo multirrejilla como
// precondicionador. Las sumas se hacen por capas y en orden, para que el
// resultado no dependa del número de hilos.
#include "fluid/grid.h"

namespace ff::fluid {
namespace {

/// Evita que un hueco cerrado, sin salida posible, haga divergir el cálculo.
constexpr float kLeak = 1e-3f;

struct Level {
    Grid<uint8_t> cells;  ///< Con borde.
    Field weight;         ///< Vecinos que no son sólidos; 0 si no es fluido.
    Field x, b, r;

    explicit Level(Grid<uint8_t> c) : cells(std::move(c)), weight(cells.nx, cells.ny, cells.nz), x(weight), b(weight), r(weight) {
        interior([&](int i, int j, int k, size_t n) {
            if (cells.data[n] != kFluid) return;
            float w = 0;
            for (const uint8_t t : {cells(i - 1, j, k), cells(i + 1, j, k), cells(i, j - 1, k), cells(i, j + 1, k),
                                    cells(i, j, k - 1), cells(i, j, k + 1)})
                w += t != kSolid;
            weight.data[n] = w > 0 ? w + kLeak : 0;
        });
    }

    template <class Fn>
    void interior(const Fn& fn) const {
        parallelFor(size_t(cells.nz - 2), 1, [&](size_t layer) {
            const int k = int(layer) + 1;
            for (int j = 1; j < cells.ny - 1; ++j) {
                size_t n = cells.index(1, j, k);
                for (int i = 1; i < cells.nx - 1; ++i, ++n) fn(i, j, k, n);
            }
        });
    }

    float neighbours(const Field& f, size_t n) const {
        const size_t dy = size_t(cells.nx), dz = dy * size_t(cells.ny);
        const float* p = &f.data[n];
        // Fuera del fluido los valores son siempre 0.
        return p[-1] + p[1] + *(p - dy) + p[dy] + *(p - dz) + p[dz];
    }

    void smooth(int color) {
        const size_t dy = size_t(cells.nx), dz = dy * size_t(cells.ny);
        parallelFor(size_t(cells.nz - 2), 1, [&](size_t layer) {
            const int k = int(layer) + 1;
            for (int j = 1; j < cells.ny - 1; ++j)
                for (int i = 1 + ((1 + j + k + color) & 1); i < cells.nx - 1; i += 2) {
                    const size_t n = size_t(i) + dy * size_t(j) + dz * size_t(k);
                    if (weight.data[n] > 0) x.data[n] = (b.data[n] + neighbours(x, n)) / weight.data[n];
                }
        });
    }
};

Grid<uint8_t> coarsen(const Grid<uint8_t>& fine) {
    const auto half = [](int n) { return (n - 2 + 1) / 2 + 2; };
    Grid<uint8_t> out(half(fine.nx), half(fine.ny), half(fine.nz));
    const auto range = [](int i, int coarse, int limit) {
        if (i == 0) return std::pair{0, 0};
        if (i == coarse - 1) return std::pair{limit - 1, limit - 1};
        return std::pair{2 * i - 1, std::min(2 * i, limit - 1)};
    };
    forEachCell(out.nx, out.ny, out.nz, [&](int i, int j, int k) {
        const auto [i0, i1] = range(i, out.nx, fine.nx);
        const auto [j0, j1] = range(j, out.ny, fine.ny);
        const auto [k0, k1] = range(k, out.nz, fine.nz);
        bool air = false, fluid = false;
        for (int z = k0; z <= k1; ++z)
            for (int y = j0; y <= j1; ++y)
                for (int x = i0; x <= i1; ++x) {
                    air = air || fine(x, y, z) == kAir;
                    fluid = fluid || fine(x, y, z) == kFluid;
                }
        const bool border = i == 0 || j == 0 || k == 0 || i == out.nx - 1 || j == out.ny - 1 || k == out.nz - 1;
        out(i, j, k) = air ? kAir : fluid && !border ? kFluid : kSolid;
    });
    return out;
}

double dot(const Field& a, const Field& b) {
    std::vector<double> layers(size_t(a.nz), 0);
    const size_t layer = size_t(a.nx) * size_t(a.ny);
    parallelFor(layers.size(), 1, [&](size_t k) {
        double sum = 0;
        for (size_t n = k * layer; n < (k + 1) * layer; ++n) sum += double(a.data[n]) * double(b.data[n]);
        layers[k] = sum;
    });
    double total = 0;
    for (const double s : layers) total += s;
    return total;
}

float largest(const Field& f) {
    float m = 0;
    for (const float v : f.data) m = std::max(m, std::abs(v));
    return m;
}

class Solver {
public:
    explicit Solver(const Grid<uint8_t>& cells) {
        levels_.emplace_back(cells);
        while (std::min({levels_.back().cells.nx, levels_.back().cells.ny, levels_.back().cells.nz}) > 6 && levels_.size() < 8)
            levels_.emplace_back(coarsen(levels_.back().cells));
    }

    Field solve(Field r) {
        Level& top = levels_[0];
        Field x(r.nx, r.ny, r.nz), q(x);
        const float target = std::max(largest(r) * 1e-3f, 1e-7f);
        Field z = precondition(r), s = z;
        double rho = dot(r, z);
        for (int iteration = 0; iteration < 60 && rho > 0; ++iteration) {
            top.interior([&](int, int, int, size_t n) {
                q.data[n] = top.weight.data[n] > 0 ? top.weight.data[n] * s.data[n] - top.neighbours(s, n) : 0;
            });
            const double bottom = dot(s, q);
            if (!(bottom > 0)) break;
            const auto alpha = float(rho / bottom);
            top.interior([&](int, int, int, size_t n) {
                x.data[n] += alpha * s.data[n];
                r.data[n] -= alpha * q.data[n];
            });
            if (largest(r) <= target) break;
            z = precondition(r);
            const double next = dot(r, z);
            const auto beta = float(next / rho);
            rho = next;
            top.interior([&](int, int, int, size_t n) { s.data[n] = z.data[n] + beta * s.data[n]; });
        }
        return x;
    }

private:
    /// Un ciclo en V, simétrico: sube deshaciendo el orden en que bajó.
    const Field& precondition(const Field& r) {
        levels_[0].b = r;
        cycle(0);
        return levels_[0].x;
    }

    void cycle(size_t depth) {
        Level& l = levels_[depth];
        l.x.fill(0);
        const int sweeps = depth + 1 == levels_.size() ? 20 : 2;
        for (int i = 0; i < sweeps; ++i) {
            l.smooth(0);
            l.smooth(1);
        }
        if (depth + 1 < levels_.size()) {
            Level& c = levels_[depth + 1];
            l.interior([&](int, int, int, size_t n) {
                l.r.data[n] = l.weight.data[n] > 0 ? l.b.data[n] - l.weight.data[n] * l.x.data[n] + l.neighbours(l.x, n) : 0;
            });
            c.interior([&](int i, int j, int k, size_t n) {
                if (!(c.weight.data[n] > 0)) return void(c.b.data[n] = 0);
                float sum = 0;
                for (int q = 0; q < 8; ++q) {
                    const int x = 2 * i - 1 + (q & 1), y = 2 * j - 1 + (q >> 1 & 1), z = 2 * k - 1 + (q >> 2);
                    if (x < l.r.nx && y < l.r.ny && z < l.r.nz) sum += l.r(x, y, z);
                }
                c.b.data[n] = sum * 0.5f;  // media de 8, por (2h)²/h²
            });
            cycle(depth + 1);
            l.interior([&](int i, int j, int k, size_t n) {
                if (l.weight.data[n] > 0) l.x.data[n] += c.x((i + 1) / 2, (j + 1) / 2, (k + 1) / 2);
            });
        }
        for (int i = 0; i < sweeps; ++i) {
            l.smooth(1);
            l.smooth(0);
        }
    }

    std::vector<Level> levels_;
};

float outflow(const Velocity& v, int i, int j, int k) {
    return v.axis[0](i + 1, j, k) - v.axis[0](i, j, k) + v.axis[1](i, j + 1, k) - v.axis[1](i, j, k) +
           v.axis[2](i, j, k + 1) - v.axis[2](i, j, k);
}

}  // namespace

void project(Velocity& v, const Grid<uint8_t>& cells, const Field* expansion) {
    Field b(cells.nx, cells.ny, cells.nz);
    forEachCell(cells.nx - 2, cells.ny - 2, cells.nz - 2, [&](int i, int j, int k) {
        if (cells(i + 1, j + 1, k + 1) != kFluid) return;
        b(i + 1, j + 1, k + 1) = (expansion ? (*expansion)(i, j, k) : 0) - outflow(v, i, j, k);
    });
    Solver solver(cells);
    // Una celda rodeada de sólidos no tiene presión que calcular.
    for (int k = 1; k < cells.nz - 1; ++k)
        for (int j = 1; j < cells.ny - 1; ++j)
            for (int i = 1; i < cells.nx - 1; ++i)
                if (cells(i - 1, j, k) == kSolid && cells(i + 1, j, k) == kSolid && cells(i, j - 1, k) == kSolid &&
                    cells(i, j + 1, k) == kSolid && cells(i, j, k - 1) == kSolid && cells(i, j, k + 1) == kSolid)
                    b(i, j, k) = 0;
    const Field p = solver.solve(std::move(b));
    for (int a = 0; a < 3; ++a) {
        Field& f = v.axis[size_t(a)];
        const int dx = a == 0, dy = a == 1, dz = a == 2;
        forEachCell(f.nx, f.ny, f.nz, [&](int i, int j, int k) {
            const size_t here = cells.index(i + 1, j + 1, k + 1), before = cells.index(i + 1 - dx, j + 1 - dy, k + 1 - dz);
            const uint8_t s = cells.data[here], t = cells.data[before];
            if (s != kSolid && t != kSolid && (s == kFluid || t == kFluid)) f(i, j, k) -= p.data[here] - p.data[before];
        });
    }
}

float worstDivergence(const Velocity& v, const Grid<uint8_t>& cells) {
    float worst = 0;
    for (int k = 0; k < cells.nz - 2; ++k)
        for (int j = 0; j < cells.ny - 2; ++j)
            for (int i = 0; i < cells.nx - 2; ++i)
                if (cells(i + 1, j + 1, k + 1) == kFluid) worst = std::max(worst, std::abs(outflow(v, i, j, k)));
    return worst;
}

}  // namespace ff::fluid
