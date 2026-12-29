#include "camera_solve.h"

#include "parallel.h"
#include "random.h"

#include <Eigen/Cholesky>
#include <Eigen/Eigenvalues>
#include <Eigen/LU>
#include <Eigen/QR>
#include <Eigen/SVD>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numeric>
#include <optional>

namespace ff {
namespace {

// ---------------------------------------------------------------- Seguimiento

/// Brillo de una imagen. Las coordenadas van de centro a centro de píxel.
struct Plane {
    int width = 0, height = 0;
    std::vector<float> value;

    Plane() = default;
    Plane(int w, int h) : width(w), height(h), value(size_t(w) * size_t(h)) {}
    float& at(int x, int y) { return value[size_t(y) * size_t(width) + size_t(x)]; }
    float edge(int x, int y) const { return value[size_t(std::clamp(y, 0, height - 1)) * size_t(width) + size_t(std::clamp(x, 0, width - 1))]; }
    float sample(float x, float y) const {
        const float px = std::clamp(x, 0.f, float(width - 1)), py = std::clamp(y, 0.f, float(height - 1));
        const int ix = std::min(int(px), std::max(width - 2, 0)), iy = std::min(int(py), std::max(height - 2, 0));
        const float fx = px - float(ix), fy = py - float(iy);
        return (edge(ix, iy) * (1 - fx) + edge(ix + 1, iy) * fx) * (1 - fy) + (edge(ix, iy + 1) * (1 - fx) + edge(ix + 1, iy + 1) * fx) * fy;
    }
    /// Lo mismo, sabiendo que cae dentro.
    float inner(float x, float y) const {
        const int ix = int(x), iy = int(y);
        const float fx = x - float(ix), fy = y - float(iy);
        const float* p = &value[size_t(iy) * size_t(width) + size_t(ix)];
        const float* q = p + width;
        return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (q[0] * (1 - fx) + q[1] * fx) * fy;
    }
    bool holds(float x, float y, float around) const { return x - around >= 0 && y - around >= 0 && x + around < float(width - 1) && y + around < float(height - 1); }
    /// Un cuadrado de 2·Radius+1 lecturas de lado, por filas.
    template <int Radius, size_t N>
    void square(float x, float y, std::array<float, N>& out) const {
        constexpr int side = 2 * Radius + 1;
        static_assert(N == size_t(side * side));
        if (!holds(x, y, float(Radius))) {
            for (int j = 0; j < side; ++j)
                for (int i = 0; i < side; ++i) out[size_t(j * side + i)] = sample(x + float(i - Radius), y + float(j - Radius));
            return;
        }
        const int ix = int(x), iy = int(y);
        const float fx = x - float(ix), fy = y - float(iy), a = (1 - fx) * (1 - fy), b = fx * (1 - fy), c = (1 - fx) * fy, d = fx * fy;
        for (int j = 0; j < side; ++j) {
            const float* p = &value[size_t(iy - Radius + j) * size_t(width) + size_t(ix - Radius)];
            const float* q = p + width;
            float* to = &out[size_t(j * side)];
            for (int i = 0; i < side; ++i) to[i] = p[i] * a + p[i + 1] * b + q[i] * c + q[i + 1] * d;
        }
    }
};

/// Suaviza con los pesos `w` a cada lado y se queda con uno de cada `step` píxeles.
Plane softened(const Plane& in, std::array<float, 3> w, int step) {
    Plane rows((in.width + step - 1) / step, in.height), out(rows.width, (in.height + step - 1) / step);
    parallelFor(size_t(rows.height), 16, [&](size_t row) {
        const int y = int(row);
        for (int x = 0; x < rows.width; ++x) {
            const int c = x * step;
            if (c >= 2 && c + 2 < in.width) {
                const float* p = &in.value[size_t(y) * size_t(in.width) + size_t(c)];
                rows.at(x, y) = w[0] * p[0] + w[1] * (p[-1] + p[1]) + w[2] * (p[-2] + p[2]);
            } else
                rows.at(x, y) = w[0] * in.edge(c, y) + w[1] * (in.edge(c - 1, y) + in.edge(c + 1, y)) + w[2] * (in.edge(c - 2, y) + in.edge(c + 2, y));
        }
    });
    parallelFor(size_t(out.height), 16, [&](size_t row) {
        const int y = int(row), c = y * step;
        for (int x = 0; x < out.width; ++x)
            out.at(x, y) = w[0] * rows.edge(x, c) + w[1] * (rows.edge(x, c - 1) + rows.edge(x, c + 1)) + w[2] * (rows.edge(x, c - 2) + rows.edge(x, c + 2));
    });
    return out;
}

constexpr int kRadius = 8, kSide = 2 * kRadius + 1, kPatch = kSide * kSide;

/// Lee un trozo y cuánto cambia en cada dirección.
void readSlopes(const Plane& image, const Vec2& at, std::array<float, kPatch>& value, std::array<float, kPatch>& dx, std::array<float, kPatch>& dy) {
    constexpr int wide = kSide + 2;
    std::array<float, size_t(wide * wide)> around{};
    image.square<kRadius + 1>(at.x(), at.y(), around);
    for (int y = 0; y < kSide; ++y)
        for (int x = 0; x < kSide; ++x) {
            const float* p = &around[size_t((y + 1) * wide + x + 1)];
            const auto i = size_t(y * kSide + x);
            value[i] = p[0], dx[i] = (p[1] - p[-1]) / 2, dy[i] = (p[wide] - p[-wide]) / 2;
        }
}

/// Resta la media y divide por el contraste: así da igual que cambie la luz.
/// Devuelve el contraste, o 0 si no hay.
template <size_t N>
float normalize(std::array<float, N>& v) {
    float mean = 0, square = 0;
    for (float a : v) mean += a;
    mean /= float(N);
    for (float& a : v) a -= mean, square += a * a;
    const float spread = std::sqrt(square / float(N));
    if (!(spread > 1e-4f)) return 0;
    for (float& a : v) a /= spread;
    return spread;
}

/// Trozo de imagen alrededor de un punto, tal como se vio la primera vez. Se busca
/// admitiendo que se estire y se incline: así el error no se acumula al avanzar.
struct Template {
    std::array<float, kPatch> value{};
    std::array<Eigen::Matrix<float, 6, 1>, kPatch> slope{};
    Eigen::Matrix<float, 6, 6> inverse = Eigen::Matrix<float, 6, 6>::Zero();
    bool useful = false;

    Template() = default;
    Template(const Plane& image, const Vec2& at) {
        std::array<float, kPatch> dx{}, dy{};
        readSlopes(image, at, value, dx, dy);
        const float spread = normalize(value);
        if (spread == 0) return;
        Eigen::Matrix<float, 6, 6> h = Eigen::Matrix<float, 6, 6>::Zero();
        size_t i = 0;
        for (int y = -kRadius; y <= kRadius; ++y)
            for (int x = -kRadius; x <= kRadius; ++x, ++i) {
                // La deformación se mide en radios, para que todo sea del mismo orden.
                const float u = float(x) / kRadius, v = float(y) / kRadius, gx = dx[i] / spread, gy = dy[i] / spread;
                slope[i] << gx, gy, gx * u, gx * v, gy * u, gy * v;
                h += slope[i] * slope[i].transpose();
            }
        h.diagonal().array() += 1e-3f * h.trace();
        inverse = h.inverse();
        useful = inverse.allFinite();
    }

    /// Ajusta el lugar y la deformación. Devuelve el parecido, hasta 1.
    float refine(const Plane& image, Vec2& at, Eigen::Matrix2f& warp) const {
        std::array<float, kPatch> seen{};
        float alike = 0;
        for (int step = 0; step < 12; ++step) {
            size_t i = 0;
            const Vec2 across = warp.col(0), down = warp.col(1);
            const bool inside = image.holds(at.x(), at.y(), float(kRadius) * (across.cwiseAbs() + down.cwiseAbs()).maxCoeff());
            for (int y = -kRadius; y <= kRadius; ++y)
                for (int x = -kRadius; x <= kRadius; ++x, ++i) {
                    const float px = at.x() + across.x() * float(x) + down.x() * float(y), py = at.y() + across.y() * float(x) + down.y() * float(y);
                    seen[i] = inside ? image.inner(px, py) : image.sample(px, py);
                }
            if (normalize(seen) == 0) return 0;
            Eigen::Matrix<float, 6, 1> b = Eigen::Matrix<float, 6, 1>::Zero();
            alike = 0;
            for (i = 0; i < size_t(kPatch); ++i) b += slope[i] * (seen[i] - value[i]), alike += seen[i] * value[i];
            alike /= float(kPatch);
            const Eigen::Matrix<float, 6, 1> d = inverse * b;
            Eigen::Matrix2f change;
            change << 1 + d[2] / kRadius, d[3] / kRadius, d[4] / kRadius, 1 + d[5] / kRadius;
            const float det = change.determinant();
            if (!d.allFinite() || !(det > 0.3f && det < 3.f)) return 0;
            warp = Eigen::Matrix2f(warp * change.inverse());
            const Vec2 move = warp * d.head<2>();
            at -= move;
            if (move.norm() < 0.005f) break;
        }
        return alike;
    }
};

using Pyramid = std::vector<Plane>;

/// Busca en `to` lo que hay en `from` alrededor de `at`, de lo borroso a lo nítido.
std::optional<Vec2> follow(const Pyramid& from, const Pyramid& to, const Vec2& at) {
    Vec2 move = Vec2::Zero();
    for (size_t level = from.size(); level-- > 0;) {
        const Plane &a = from[level], &b = to[level];
        const Vec2 p = at / float(1 << level);
        std::array<float, kPatch> value{}, dx{}, dy{}, seen{};
        readSlopes(a, p, value, dx, dy);
        const float spread = normalize(value);
        float xx = 0, xy = 0, yy = 0;
        for (size_t i = 0; i < size_t(kPatch); ++i) xx += dx[i] * dx[i], xy += dx[i] * dy[i], yy += dy[i] * dy[i];
        const float det = xx * yy - xy * xy;
        // De lejos puede no verse nada: se sigue con el nivel siguiente.
        if (spread == 0 || !(det > 1e-4f * (xx + yy) * (xx + yy))) {
            if (level == 0) return std::nullopt;
            move *= 2;
            continue;
        }
        const Vec2 start = move;
        for (int step = 0; step < 10; ++step) {
            b.square<kRadius>(p.x() + move.x(), p.y() + move.y(), seen);
            if (normalize(seen) == 0) break;
            float bx = 0, by = 0;
            for (size_t i = 0; i < size_t(kPatch); ++i) {
                const float d = (seen[i] - value[i]) * spread;
                bx += dx[i] * d, by += dy[i] * d;
            }
            const Vec2 d((yy * bx - xy * by) / det, (xx * by - xy * bx) / det);
            move -= d;
            if (d.norm() < 0.02f) break;
        }
        if (!move.allFinite() || (move - start).norm() > float(2 * kRadius)) {
            if (level == 0) return std::nullopt;
            move = start;
        }
        if (level > 0) move *= 2;
    }
    return Vec2(at + move);
}

/// Impide poner un punto a menos de cierta distancia de otro.
class Spacing {
public:
    Spacing(int width, int height, float distance)
        : distance_(std::max(distance, 1.f)), columns_(int(float(width) / distance_) + 1), rows_(int(float(height) / distance_) + 1), cells_(size_t(columns_) * size_t(rows_)) {}
    bool place(const Vec2& p) {
        const int cx = std::clamp(int(p.x() / distance_), 0, columns_ - 1), cy = std::clamp(int(p.y() / distance_), 0, rows_ - 1);
        for (int y = std::max(cy - 1, 0); y <= std::min(cy + 1, rows_ - 1); ++y)
            for (int x = std::max(cx - 1, 0); x <= std::min(cx + 1, columns_ - 1); ++x)
                for (const Vec2& q : cells_[size_t(y * columns_ + x)])
                    if ((p - q).squaredNorm() < distance_ * distance_) return false;
        cells_[size_t(cy * columns_ + cx)].push_back(p);
        return true;
    }

private:
    float distance_;
    int columns_, rows_;
    std::vector<std::vector<Vec2>> cells_;
};

struct Corner {
    float score;
    int x, y;
};

/// Lugares con detalle en dos direcciones, de mejor a peor.
std::vector<Corner> findCorners(const Plane& image) {
    const int w = image.width, h = image.height, r = 3, border = kRadius + 1;
    if (w <= 2 * border || h <= 2 * border) return {};
    Plane xx(w, h), xy(w, h), yy(w, h), score(w, h);
    parallelFor(size_t(h), 16, [&](size_t row) {
        const int y = int(row);
        std::vector<Vec3> line(static_cast<size_t>(w));
        for (int x = 0; x < w; ++x) {
            const float dx = (image.edge(x + 1, y) - image.edge(x - 1, y)) / 2, dy = (image.edge(x, y + 1) - image.edge(x, y - 1)) / 2;
            line[size_t(x)] = Vec3(dx * dx, dx * dy, dy * dy);
        }
        for (int x = 0; x < w; ++x) {
            Vec3 sum = Vec3::Zero();
            for (int k = std::max(x - r, 0); k <= std::min(x + r, w - 1); ++k) sum += line[size_t(k)];
            xx.at(x, y) = sum.x(), xy.at(x, y) = sum.y(), yy.at(x, y) = sum.z();
        }
    });
    parallelFor(size_t(h), 16, [&](size_t row) {
        const int y = int(row);
        for (int x = 0; x < w; ++x) {
            float a = 0, b = 0, c = 0;
            for (int k = -r; k <= r; ++k) a += xx.edge(x, y + k), b += xy.edge(x, y + k), c += yy.edge(x, y + k);
            const float count = float((2 * r + 1) * (2 * r + 1));
            score.at(x, y) = ((a + c) / 2 - std::sqrt((a - c) * (a - c) / 4 + b * b)) / count;
        }
    });
    std::vector<Corner> found;
    float best = 0;
    for (int y = border; y < h - border; ++y)
        for (int x = border; x < w - border; ++x) best = std::max(best, score.at(x, y));
    // Por debajo del primer valor solo hay grano o los cuadros del JPG.
    const float least = std::max(6e-6f, best * 3e-4f);
    for (int y = border; y < h - border; ++y)
        for (int x = border; x < w - border; ++x) {
            const float s = score.at(x, y);
            if (s < least) continue;
            bool top = true;
            for (int j = -1; j <= 1 && top; ++j)
                for (int i = -1; i <= 1; ++i) {
                    const float other = score.at(x + i, y + j);
                    if (other > s || (other == s && (j < 0 || (j == 0 && i < 0)))) top = false;
                }
            if (top) found.push_back({s, x, y});
        }
    std::stable_sort(found.begin(), found.end(), [](const Corner& a, const Corner& b) { return a.score > b.score; });
    return found;
}

}  // namespace

struct FeatureTracker::Impl {
    struct Live {
        Track track;
        Vec2 at;  // de centro a centro de píxel
        Eigen::Matrix2f warp = Eigen::Matrix2f::Identity();
        Template look;
    };

    int wanted = 0, frame = 0;
    int renewed = 0;  ///< Último fotograma en el que se buscaron esquinas.
    Pyramid last;
    std::vector<Live> live;
    std::vector<Track> done;

    void close(Live& l) {
        // Con dos fotogramas no se puede comprobar nada.
        if (l.track.places.size() >= 3) done.push_back(std::move(l.track));
    }

    void advance(const Pyramid& next) {
        std::vector<char> lost(live.size(), 0);
        const Plane& image = next[0];
        parallelFor(live.size(), 8, [&](size_t i) {
            Live& l = live[i];
            lost[i] = 1;
            const auto found = follow(last, next, l.at);
            if (!found) return;
            const auto inside = [&](const Vec2& p) {
                return p.x() >= kRadius && p.y() >= kRadius && p.x() < float(image.width - kRadius) && p.y() < float(image.height - kRadius);
            };
            if (!inside(*found)) return;
            const auto back = follow(next, last, *found);
            if (!back || (*back - l.at).norm() > 0.7f) return;
            Vec2 exact = *found;
            Eigen::Matrix2f warp = l.warp;
            const float alike = l.look.refine(image, exact, warp);
            const float size = warp.determinant();
            if (alike > 0.8f && (exact - *found).norm() < 1.f && inside(exact)) {
                l.at = exact, l.warp = warp;
                // Ha cambiado mucho desde que se vio: a partir de aquí se busca como es ahora.
                if (alike < 0.93f || size < 0.6f || size > 1.7f || (warp - Eigen::Matrix2f::Identity()).norm() > 0.6f) l.look = Template(image, l.at), l.warp.setIdentity();
            } else {
                // Lo que ya no se parece nada ha quedado tapado.
                if (alike < 0.5f) return;
                l.at = *found;
                l.look = Template(image, l.at), l.warp.setIdentity();
            }
            lost[i] = !l.look.useful;
        });
        // Si dos puntos se juntan, uno de ellos se ha soltado: se queda el que lleva más tiempo.
        Spacing spacing(image.width, image.height, 3);
        std::vector<Live> kept;
        kept.reserve(live.size());
        for (size_t i = 0; i < live.size(); ++i) {
            if (lost[i] || !spacing.place(live[i].at)) {
                close(live[i]);
                continue;
            }
            live[i].track.places.push_back(live[i].at + Vec2(0.5f, 0.5f));
            kept.push_back(std::move(live[i]));
        }
        live = std::move(kept);
    }

    void renew(const Plane& image, const TrackFrame& source) {
        // Buscar esquinas cuesta: no se hace en todos los fotogramas, salvo que falten muchas.
        if (frame > 0 && live.size() * 10 >= size_t(wanted) * 7 && frame - renewed < 4) return;
        renewed = frame;
        const std::vector<Corner> corners = findCorners(image);
        const float apart = std::sqrt(float(image.width) * float(image.height) / float(wanted));
        // Primero, bien repartidos por toda la imagen; si faltan, más juntos.
        for (const float share : {1.1f, 0.75f, 0.4f}) {
            const size_t limit = share > 1 ? size_t(wanted) * 5 / 4 : size_t(wanted);
            Spacing spacing(image.width, image.height, std::max(apart * share, 4.f));
            for (const Live& l : live) spacing.place(l.at);
            const size_t before = live.size();
            for (const Corner& c : corners) {
                if (live.size() >= limit) break;
                const Vec2 at(float(c.x), float(c.y));
                if (!spacing.place(at)) continue;
                Live l;
                l.at = at;
                l.track.first = frame;
                l.track.places.push_back(at + Vec2(0.5f, 0.5f));
                l.track.color = source.color[size_t(c.y) * size_t(source.width) + size_t(c.x)];
                live.push_back(std::move(l));
            }
            parallelFor(live.size() - before, 16, [&](size_t i) { live[before + i].look = Template(image, live[before + i].at); });
        }
    }
};

FeatureTracker::FeatureTracker(int wanted) : impl_(std::make_unique<Impl>()) { impl_->wanted = std::max(wanted, 8); }
FeatureTracker::~FeatureTracker() = default;

void FeatureTracker::add(const TrackFrame& frame) {
    Plane gray(frame.width, frame.height);
    parallelFor(gray.value.size(), 8192, [&](size_t i) { gray.value[i] = frame.color[i].dot(Vec3(0.299f, 0.587f, 0.114f)); });
    Pyramid next;
    // Un poco borrosa: entre píxeles se lee mejor, y se nota menos el grano.
    next.push_back(softened(gray, {0.5f, 0.25f, 0}, 1));
    while (next.size() < 6 && std::min(next.back().width, next.back().height) >= 48) next.push_back(softened(next.back(), {0.375f, 0.25f, 0.0625f}, 2));
    Impl& m = *impl_;
    if (!m.last.empty() && (m.last[0].width != frame.width || m.last[0].height != frame.height)) throw std::invalid_argument("Los fotogramas deben medir lo mismo");
    if (!m.last.empty()) m.advance(next);
    m.renew(next[0], frame);
    m.last = std::move(next);
    ++m.frame;
}

std::vector<Track> FeatureTracker::finish() {
    Impl& m = *impl_;
    for (auto& l : m.live) m.close(l);
    m.live.clear();
    m.last.clear();
    m.frame = 0;
    // El orden no debe depender de cuándo se pierde cada uno.
    std::stable_sort(m.done.begin(), m.done.end(), [](const Track& a, const Track& b) { return a.first < b.first; });
    return std::move(m.done);
}

namespace {

// ------------------------------------------------------------------- Solución

using Mat3d = Eigen::Matrix3d;

struct Stopped {};

constexpr const char* kNoMotion =
    "No se ha encontrado un movimiento de cámara que explique lo que se ve: puede que casi todo se mueva por su cuenta o que haya muy pocos puntos fiables";

struct Pose {
    Mat3d rotation = Mat3d::Identity();
    Vec3d center = Vec3d::Zero();
};

/// Matriz que hace el producto vectorial por `v`.
Mat3d crossing(const Vec3d& v) {
    Mat3d m;
    m << 0, -v.z(), v.y(), v.z(), 0, -v.x(), -v.y(), v.x(), 0;
    return m;
}

Mat3d turnBy(const Vec3d& v) {
    const double angle = v.norm();
    return angle < 1e-12 ? Mat3d(Mat3d::Identity() + crossing(v)) : Mat3d(Eigen::AngleAxisd(angle, v / angle).toRotationMatrix());
}

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    const auto middle = v.begin() + std::ptrdiff_t(v.size() / 2);
    std::nth_element(v.begin(), middle, v.end());
    return *middle;
}

constexpr double kHidden = 1e4;  ///< Error al cuadrado de lo que queda detrás de la cámara.
constexpr double kUsualFov = 37;  ///< Grados en vertical de un objetivo corriente.
constexpr double kGate = 3;      ///< Píxeles a partir de los cuales una medida es falsa.

/// Lo que se va sabiendo de la toma.
struct Model {
    bool turning = false;  ///< Cámara que solo gira: los puntos son direcciones.
    double focal = 0;
    std::vector<Pose> poses;    ///< Por fotograma.
    std::vector<char> solved;
    std::vector<Vec3d> points;  ///< Por track.
    std::vector<char> known;
    std::vector<char> banned;   ///< Los que se mueven por su cuenta.
};

struct Pair {
    int a, b;
};

class Solver {
public:
    Solver(const std::vector<Track>& tracks, int frames, double width, double height, double focal, std::stop_token stop)
        : tracks_(tracks), frames_(frames), middle_(width / 2, height / 2), height_(height), diagonal_(std::hypot(width, height)), fixedFocal_(focal), stop_(std::move(stop)) {
        seen_.resize(size_t(frames));
        for (size_t t = 0; t < tracks.size(); ++t)
            for (int f = std::max(tracks[t].first, 0); f < std::min(tracks[t].end(), frames); ++f) seen_[size_t(f)].push_back(int(t));
    }

    CameraSolution run() {
        CameraSolution out;
        out.width = 2 * middle_.x(), out.height = height_;
        out.cameras.resize(size_t(frames_));
        out.problem = solve(out);
        return out;
    }

private:
    void check() const {
        if (stop_.stop_requested()) throw Stopped{};
    }
    /// Desde el centro de la imagen.
    Vec2d place(int track, int frame) const {
        const Track& t = tracks_[size_t(track)];
        return Vec2d(t.places[size_t(frame - t.first)].cast<double>() - middle_);
    }
    bool sees(int track, int frame) const { return frame >= tracks_[size_t(track)].first && frame < tracks_[size_t(track)].end(); }
    static Vec3d ray(const Vec2d& p, double focal) { return Vec3d(p.x() / focal, p.y() / focal, 1); }

    std::vector<int> shared(int a, int b) const {
        std::vector<int> out;
        for (int t : seen_[size_t(a)])
            if (sees(t, b)) out.push_back(t);
        return out;
    }
    double motion(int a, int b) const {
        std::vector<double> moves;
        for (int t : shared(a, b)) moves.push_back((place(t, a) - place(t, b)).norm());
        return median(std::move(moves));
    }

    static double errorOf(const Pose& c, double focal, const Vec3d& point, const Vec2d& seen) {
        const Vec3d p = c.rotation * (point - c.center);
        if (!(p.z() > 1e-9 * p.norm())) return kHidden;
        return std::min((Vec2d(p.head<2>() * (focal / p.z())) - seen).squaredNorm(), kHidden);
    }
    double errorOf(const Model& m, int track, int frame) const {
        return errorOf(m.poses[size_t(frame)], m.focal, m.points[size_t(track)], place(track, frame));
    }

    // ----------------------------------------------------- Ajuste conjunto

    struct Seen {
        int camera = 0;
        Vec2d at = Vec2d::Zero();
        Eigen::Matrix<double, 6, 3> cross = Eigen::Matrix<double, 6, 3>::Zero();  ///< Cómo se influyen la cámara y el punto.
    };
    struct Spot {
        int track = 0;
        std::vector<Seen> seen = {};
        Eigen::RowVector3d focalCross = Eigen::RowVector3d::Zero();
        Mat3d inverse = Mat3d::Zero();
        Vec3d pull = Vec3d::Zero();
    };

    static double softCost(double e2) { return std::log1p(e2); }

    /// Mejora a la vez las cámaras de `list`, los puntos que ven y, si se pide, la
    /// focal. Quien se equivoca más de `gate` píxeles no participa. Si se pide
    /// `doubt`, calcula lo inseguro que es el logaritmo de la focal.
    void adjust(Model& m, const std::vector<int>& list, bool withFocal, double gate, int steps, double* doubt = nullptr) const {
        std::vector<int> slot(size_t(frames_), -1), cameras;
        for (int f : list)
            if (m.solved[size_t(f)]) slot[size_t(f)] = int(cameras.size()), cameras.push_back(f);
        std::vector<Spot> spots;
        size_t count = 0;
        for (size_t t = 0; t < tracks_.size(); ++t) {
            if (!m.known[t]) continue;
            Spot s;
            s.track = int(t);
            for (int f = std::max(tracks_[t].first, 0); f < std::min(tracks_[t].end(), frames_); ++f)
                if (slot[size_t(f)] >= 0 && errorOf(m, int(t), f) < gate * gate) {
                    Seen& o = s.seen.emplace_back();
                    o.camera = slot[size_t(f)], o.at = place(int(t), f);
                }
            if (s.seen.size() < 2) continue;
            count += s.seen.size();
            spots.push_back(std::move(s));
        }
        const size_t n = cameras.size() * 6 + 1;
        if (cameras.empty() || spots.empty() || 2 * count < n) return;
        const Eigen::Index last = Eigen::Index(n) - 1;

        const auto total = [&](const Model& model) {
            std::vector<double> part(spots.size());
            parallelFor(spots.size(), 32, [&](size_t i) {
                double sum = 0;
                for (const Seen& o : spots[i].seen)
                    sum += softCost(errorOf(model.poses[size_t(cameras[size_t(o.camera)])], model.focal, model.points[size_t(spots[i].track)], o.at));
                part[i] = sum;
            });
            return std::accumulate(part.begin(), part.end(), 0.) + prior(model.focal, withFocal);
        };

        struct Share {
            Eigen::MatrixXd s;
            Eigen::VectorXd b, diagonal;
        };
        // Un número fijo de partes: la suma no depende de los hilos.
        const size_t parts = std::clamp<size_t>(spots.size() / 24, 1, 12);
        std::vector<Share> shares(parts);
        // Ecuaciones de las cámaras, con los puntos ya despejados.
        const auto reduce = [&](double damping, bool usePrior) {
            parallelFor(parts, 1, [&](size_t part) {
                Share& share = shares[part];
                share.s.setZero(Eigen::Index(n), Eigen::Index(n));
                share.b.setZero(Eigen::Index(n));
                share.diagonal.setZero(Eigen::Index(n));
                for (size_t i = part * spots.size() / parts; i < (part + 1) * spots.size() / parts; ++i) {
                    Spot& spot = spots[i];
                    const Vec3d& point = m.points[size_t(spot.track)];
                    Mat3d v = Mat3d::Zero();
                    Vec3d pull = Vec3d::Zero();
                    spot.focalCross.setZero();
                    for (Seen& o : spot.seen) {
                        const Pose& c = m.poses[size_t(cameras[size_t(o.camera)])];
                        const Vec3d p = c.rotation * (point - c.center);
                        o.cross.setZero();
                        if (!(p.z() > 1e-9 * p.norm())) continue;
                        const double k = m.focal / p.z();
                        const Vec2d shown = p.head<2>() * k, off = shown - o.at;
                        const double weight = 1 / (1 + off.squaredNorm());
                        Eigen::Matrix<double, 2, 3> lens;
                        lens << k, 0, -shown.x() / p.z(), 0, k, -shown.y() / p.z();
                        const Eigen::Matrix<double, 2, 3> byPoint = lens * c.rotation;
                        Eigen::Matrix<double, 2, 6> byCamera;
                        byCamera.leftCols<3>() = -lens * crossing(p);
                        if (m.turning) byCamera.rightCols<3>().setZero();
                        else byCamera.rightCols<3>() = -byPoint;
                        const Eigen::Index at = o.camera * 6;
                        share.s.block<6, 6>(at, at).noalias() += weight * byCamera.transpose() * byCamera;
                        share.b.segment<6>(at).noalias() -= weight * byCamera.transpose() * off;
                        v.noalias() += weight * byPoint.transpose() * byPoint;
                        pull.noalias() -= weight * byPoint.transpose() * off;
                        o.cross.noalias() = weight * byCamera.transpose() * byPoint;
                        if (withFocal) {
                            share.s.block<1, 6>(last, at).noalias() += weight * shown.transpose() * byCamera;
                            share.s(last, last) += weight * shown.squaredNorm();
                            share.b[last] -= weight * shown.dot(off);
                            spot.focalCross.noalias() += weight * shown.transpose() * byPoint;
                        }
                    }
                    v.diagonal() += damping * v.diagonal() + Vec3d::Constant(1e-12 * v.trace() + 1e-30);
                    spot.inverse = v.inverse();
                    spot.pull = pull;
                }
                share.diagonal = share.s.diagonal();
                for (size_t i = part * spots.size() / parts; i < (part + 1) * spots.size() / parts; ++i) {
                    const Spot& spot = spots[i];
                    const Vec3d move = spot.inverse * spot.pull;
                    for (size_t a = 0; a < spot.seen.size(); ++a) {
                        const Eigen::Index row = spot.seen[a].camera * 6;
                        const Eigen::Matrix<double, 6, 3> y = spot.seen[a].cross * spot.inverse;
                        share.b.segment<6>(row).noalias() -= spot.seen[a].cross * move;
                        for (size_t b = 0; b <= a; ++b)
                            share.s.block<6, 6>(row, spot.seen[b].camera * 6).noalias() -= y.lazyProduct(spot.seen[b].cross.transpose());
                        if (withFocal) share.s.block<1, 6>(last, row).noalias() -= spot.focalCross * y.transpose();
                    }
                    if (withFocal) {
                        share.s(last, last) -= spot.focalCross * spot.inverse * spot.focalCross.transpose();
                        share.b[last] -= spot.focalCross.dot(move);
                    }
                }
            });
            for (size_t part = 1; part < parts; ++part) shares[0].s += shares[part].s, shares[0].b += shares[part].b, shares[0].diagonal += shares[part].diagonal;
            Share& all = shares[0];
            if (withFocal && usePrior) {
                all.s(last, last) += kPrior, all.diagonal[last] += kPrior;
                all.b[last] -= kPrior * std::log(m.focal / usualFocal());
            }
            for (Eigen::Index i = 0; i < Eigen::Index(n); ++i) all.s(i, i) += damping * all.diagonal[i] + (all.diagonal[i] > 0 ? 0. : 1.);
        };

        double damping = 1e-4, cost = total(m);
        for (int step = 0; step < steps; ++step) {
            check();
            reduce(damping, true);
            const Eigen::LDLT<Eigen::MatrixXd> solver(shares[0].s);
            const Eigen::VectorXd d = solver.solve(shares[0].b);
            Model next = m;
            bool valid = solver.info() == Eigen::Success && d.allFinite() && std::abs(d[last]) < 1;
            if (valid) {
                for (size_t k = 0; k < cameras.size(); ++k) {
                    Pose& c = next.poses[size_t(cameras[k])];
                    c.rotation = Eigen::Quaterniond(Mat3d(turnBy(d.segment<3>(Eigen::Index(k) * 6)) * c.rotation)).normalized().toRotationMatrix();
                    c.center += d.segment<3>(Eigen::Index(k) * 6 + 3);
                }
                if (withFocal) next.focal *= std::exp(d[last]);
                parallelFor(spots.size(), 64, [&](size_t i) {
                    const Spot& spot = spots[i];
                    Vec3d pull = spot.pull;
                    for (const Seen& o : spot.seen) pull -= o.cross.transpose() * d.segment<6>(o.camera * 6);
                    if (withFocal) pull -= spot.focalCross.transpose() * d[last];
                    next.points[size_t(spot.track)] += spot.inverse * pull;
                });
            }
            const double after = valid ? total(next) : cost;
            if (valid && after < cost) {
                const bool still = cost - after < 1e-6 * cost;
                m = std::move(next);
                cost = after;
                damping = std::max(damping * 0.1, 1e-9);
                if (still) break;
            } else {
                damping *= 10;
                if (damping > 1e6) break;
            }
        }
        if (m.turning)
            for (const Spot& s : spots) m.points[size_t(s.track)].normalize();
        if (doubt) {
            *doubt = 0;
            if (!withFocal) return;
            // La primera estimación no cuenta: interesa lo que dicen las imágenes.
            reduce(1e-9, false);
            Eigen::VectorXd one = Eigen::VectorXd::Zero(Eigen::Index(n));
            one[last] = 1;
            const double spread = Eigen::LDLT<Eigen::MatrixXd>(shares[0].s).solve(one)[last];
            std::vector<double> errors;
            for (const Spot& s : spots)
                for (const Seen& o : s.seen) errors.push_back(errorOf(m.poses[size_t(cameras[size_t(o.camera)])], m.focal, m.points[size_t(s.track)], o.at));
            const double noise = std::max(median(std::move(errors)) / 1.386, 1e-4);
            *doubt = spread > 0 ? std::sqrt(spread * noise) : 10;
        }
    }

    static constexpr double kPrior = 2;
    double usualFocal() const { return focalOfFov(kUsualFov, height_); }
    /// Solo se nota si las imágenes no dicen nada de la focal.
    double prior(double focal, bool used) const {
        const double off = std::log(focal / usualFocal());
        return used ? kPrior * off * off : 0;
    }

    // ------------------------------------------------------ Puntos y cámaras

    /// Sitúa un punto con los fotogramas ya resueltos que lo ven. `least`: ángulo mínimo entre miradas.
    bool locate(Model& m, int track, double least) const {
        const Track& t = tracks_[size_t(track)];
        std::vector<int> frames;
        for (int f = std::max(t.first, 0); f < std::min(t.end(), frames_); ++f)
            if (m.solved[size_t(f)]) frames.push_back(f);
        if (frames.size() < 2) return false;
        Vec3d point;
        Mat3d a = Mat3d::Zero();
        Vec3d b = Vec3d::Zero(), sum = Vec3d::Zero();
        for (int f : frames) {
            const Pose& c = m.poses[size_t(f)];
            const Vec3d d = c.rotation.transpose() * ray(place(track, f), m.focal).normalized();
            const Mat3d side = Mat3d::Identity() - d * d.transpose();
            a += side, b += side * c.center, sum += d;
        }
        if (m.turning) point = sum.normalized();
        else {
            point = a.ldlt().solve(b);
            if (!point.allFinite()) return false;
            for (int step = 0; step < 6; ++step) {
                Mat3d h = Mat3d::Zero();
                Vec3d g = Vec3d::Zero();
                for (int f : frames) {
                    const Pose& c = m.poses[size_t(f)];
                    const Vec3d p = c.rotation * (point - c.center);
                    if (!(p.z() > 1e-9 * p.norm())) return false;
                    const double k = m.focal / p.z();
                    const Vec2d off = Vec2d(p.head<2>() * k) - place(track, f);
                    Eigen::Matrix<double, 2, 3> j;
                    j << k, 0, -p.x() * k / p.z(), 0, k, -p.y() * k / p.z();
                    j = (j * c.rotation).eval();
                    const double w = 1 / (1 + off.squaredNorm());
                    h += w * j.transpose() * j, g += w * j.transpose() * off;
                }
                h.diagonal() *= 1 + 1e-6;
                const Vec3d d = h.ldlt().solve(g);
                if (!d.allFinite()) return false;
                point -= d;
                if (d.norm() < 1e-7 * point.norm()) break;
            }
        }
        size_t good = 0;
        int first = -1, end = -1;
        for (int f : frames)
            if (errorOf(m.poses[size_t(f)], m.focal, point, place(track, f)) < kGate * kGate) {
                if (first < 0) first = f;
                end = f;
                ++good;
            }
        if (good < 2 || good * 10 < frames.size() * 6) return false;
        if (!m.turning && angleBetween(m, point, first, end) < least) return false;
        m.points[size_t(track)] = point;
        m.known[size_t(track)] = 1;
        return true;
    }
    static double angleBetween(const Model& m, const Vec3d& point, int a, int b) {
        const Vec3d u = point - m.poses[size_t(a)].center, v = point - m.poses[size_t(b)].center;
        return std::atan2(u.cross(v).norm(), u.dot(v));
    }

    /// Vuelve a situar los puntos que faltan y olvida los que no encajan.
    void refresh(Model& m) const {
        check();
        std::vector<char> known(tracks_.size(), 0);
        parallelFor(tracks_.size(), 16, [&](size_t t) {
            if (m.banned[t]) return;
            if (!m.known[t]) {
                known[t] = locate(m, int(t), 0.2 * kPi / 180);
                return;
            }
            size_t good = 0, all = 0;
            for (int f = std::max(tracks_[t].first, 0); f < std::min(tracks_[t].end(), frames_); ++f)
                if (m.solved[size_t(f)]) ++all, good += errorOf(m, int(t), f) < kGate * kGate;
            known[t] = good >= 2 && good * 10 >= all * 6;
        });
        m.known = std::move(known);
    }

    struct Match {
        Vec3d point;
        Vec2d at;
    };

    /// Mueve una cámara hasta que los puntos caen donde se ven.
    static void aim(Pose& c, double focal, bool turning, const std::vector<Match>& matches, const std::vector<int>& use, bool robust, int steps) {
        const auto total = [&](const Pose& pose) {
            double sum = 0;
            for (int i : use) {
                const double e = errorOf(pose, focal, matches[size_t(i)].point, matches[size_t(i)].at);
                sum += robust ? softCost(e) : e;
            }
            return sum;
        };
        double cost = total(c), damping = 1e-6;
        for (int step = 0; step < steps; ++step) {
            Eigen::Matrix<double, 6, 6> h = Eigen::Matrix<double, 6, 6>::Zero();
            Eigen::Matrix<double, 6, 1> g = Eigen::Matrix<double, 6, 1>::Zero();
            for (int i : use) {
                const Match& o = matches[size_t(i)];
                const Vec3d p = c.rotation * (o.point - c.center);
                if (!(p.z() > 1e-9 * p.norm())) continue;
                const double k = focal / p.z();
                const Vec2d off = Vec2d(p.head<2>() * k) - o.at;
                Eigen::Matrix<double, 2, 3> lens;
                lens << k, 0, -p.x() * k / p.z(), 0, k, -p.y() * k / p.z();
                Eigen::Matrix<double, 2, 6> j;
                j.leftCols<3>() = -lens * crossing(p);
                if (turning) j.rightCols<3>().setZero();
                else j.rightCols<3>() = -lens * c.rotation;
                const double w = robust ? 1 / (1 + off.squaredNorm()) : 1;
                h.noalias() += w * j.transpose() * j;
                g.noalias() += w * j.transpose() * off;
            }
            if (turning) h.bottomRightCorner<3, 3>().setIdentity();
            bool better = false;
            for (int attempt = 0; attempt < 5 && !better; ++attempt) {
                Eigen::Matrix<double, 6, 6> damped = h;
                damped.diagonal() *= 1 + damping;
                const Eigen::Matrix<double, 6, 1> d = damped.ldlt().solve(g);
                Pose next = c;
                if (d.allFinite()) {
                    next.rotation = Eigen::Quaterniond(Mat3d(turnBy(-d.head<3>()) * c.rotation)).normalized().toRotationMatrix();
                    next.center -= d.tail<3>();
                    if (const double after = total(next); after < cost) {
                        better = true;
                        if (cost - after < 1e-8 * cost) step = steps;
                        c = next, cost = after;
                        damping = std::max(damping / 10, 1e-9);
                    }
                }
                if (!better) damping = std::max(damping * 30, 1e-4);
            }
            if (!better) break;
        }
    }

    /// Coloca la cámara de un fotograma a partir de los puntos conocidos.
    bool resect(Model& m, int frame, const std::vector<Pose>& guesses) const {
        std::vector<Match> matches;
        for (int t : seen_[size_t(frame)])
            if (m.known[size_t(t)]) matches.push_back({m.points[size_t(t)], place(t, frame)});
        if (matches.size() < 8) return false;
        std::vector<int> all(matches.size());
        std::iota(all.begin(), all.end(), 0);
        const auto score = [&](const Pose& c) {
            double sum = 0;
            for (const Match& o : matches) sum += std::min(errorOf(c, m.focal, o.point, o.at), kGate * kGate);
            return sum;
        };
        const auto inliers = [&](const Pose& c) {
            size_t good = 0;
            for (const Match& o : matches) good += errorOf(c, m.focal, o.point, o.at) < kGate * kGate;
            return good;
        };
        Pose best = guesses.front();
        double bestScore = std::numeric_limits<double>::max();
        const auto consider = [&](const Pose& c) {
            if (const double s = score(c); s < bestScore) best = c, bestScore = s;
        };
        for (Pose c : guesses) {
            aim(c, m.focal, m.turning, matches, all, true, 25);
            consider(c);
        }
        if (inliers(best) * 10 < matches.size() * 7) {
            // Muchos puntos no encajan: se prueba con pocos cada vez, hasta dar con los buenos.
            Random random(0x5eed, uint64_t(frame));
            for (int attempt = 0; attempt < 120; ++attempt) {
                std::vector<int> some;
                while (some.size() < 5) {
                    const int i = int(random.unit() * double(matches.size()));
                    if (std::find(some.begin(), some.end(), i) == some.end()) some.push_back(i);
                }
                Pose c = guesses[size_t(attempt) % guesses.size()];
                aim(c, m.focal, m.turning, matches, some, false, 8);
                consider(c);
            }
            aim(best, m.focal, m.turning, matches, all, true, 25);
        }
        if (const size_t good = inliers(best); good < 8 || good * 10 < matches.size() * 4) return false;
        m.poses[size_t(frame)] = best;
        m.solved[size_t(frame)] = 1;
        return true;
    }

    /// Posturas de partida para un fotograma: las de los resueltos más cercanos.
    std::vector<Pose> guesses(const Model& m, int frame) const {
        const auto next = [&](int f, int step) {
            for (f += step; f >= 0 && f < frames_; f += step)
                if (m.solved[size_t(f)]) return f;
            return -1;
        };
        const auto between = [&](int a, int b, double t) {
            const Pose &p = m.poses[size_t(a)], &q = m.poses[size_t(b)];
            const Eigen::AngleAxisd turn(Mat3d(q.rotation * p.rotation.transpose()));
            return Pose{turnBy(turn.axis() * (turn.angle() * t)) * p.rotation, p.center + (q.center - p.center) * t};
        };
        const int a = next(frame, -1), b = next(frame, 1);
        if (a >= 0 && b >= 0) return {between(a, b, double(frame - a) / double(b - a)), m.poses[size_t(frame - a < b - frame ? a : b)]};
        const int side = a >= 0 ? a : b;
        if (side < 0) return {Pose{}};
        const int other = next(side, a >= 0 ? -1 : 1);
        std::vector<Pose> out{m.poses[size_t(side)]};
        if (other >= 0) out.push_back(between(other, side, 1 + std::min(double(frame - side) / double(side - other), 1.5)));
        return out;
    }

    // ------------------------------------------------------- Par de partida

    /// Matrices esenciales de cinco parejas de miradas (método de Stewénius).
    static std::vector<Mat3d> fivePoints(const std::array<Vec3d, 5>& p, const std::array<Vec3d, 5>& q) {
        Eigen::Matrix<double, 9, 5> rows;
        for (int i = 0; i < 5; ++i)
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) rows(r * 3 + c, i) = q[size_t(i)][r] * p[size_t(i)][c];
        // Lo que queda perpendicular a las cinco ecuaciones.
        const Eigen::Matrix<double, 9, 9> basis = Eigen::HouseholderQR<Eigen::Matrix<double, 9, 5>>(rows).householderQ();
        // E = x·e0 + y·e1 + z·e2 + e3. Los polinomios van por grados: x, y, z, 1.
        static const auto tables = [] {
            // x³ x²y xy² y³ x²z xyz y²z xz² yz² z³ x² xy y² xz yz z² x y z 1
            constexpr int power[20][3] = {{3, 0, 0}, {2, 1, 0}, {1, 2, 0}, {0, 3, 0}, {2, 0, 1}, {1, 1, 1}, {0, 2, 1}, {1, 0, 2}, {0, 1, 2}, {0, 0, 3},
                                          {2, 0, 0}, {1, 1, 0}, {0, 2, 0}, {1, 0, 1}, {0, 1, 1}, {0, 0, 2}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
            struct Tables {
                int two[4][4], three[10][4];
            } t{};
            const auto find = [&](int x, int y, int z) {
                for (int i = 0; i < 20; ++i)
                    if (power[i][0] == x && power[i][1] == y && power[i][2] == z) return i;
                return 0;
            };
            for (int a = 0; a < 10; ++a)
                for (int b = 0; b < 4; ++b) {
                    const int *u = power[10 + a], *v = power[16 + b];
                    t.three[a][b] = find(u[0] + v[0], u[1] + v[1], u[2] + v[2]);
                    if (a < 4) t.two[a][b] = find(power[16 + a][0] + v[0], power[16 + a][1] + v[1], power[16 + a][2] + v[2]) - 10;
                }
            return t;
        }();
        using One = Eigen::Matrix<double, 1, 4>;
        using Two = Eigen::Matrix<double, 1, 10>;
        using Three = Eigen::Matrix<double, 1, 20>;
        One e[3][3];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) e[r][c] = basis.block<1, 4>(r * 3 + c, 5);
        const auto two = [&](const One& a, const One& b) {
            Two out = Two::Zero();
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) out[tables.two[i][j]] += a[i] * b[j];
            return out;
        };
        const auto three = [&](const Two& a, const One& b) {
            Three out = Three::Zero();
            for (int i = 0; i < 10; ++i)
                for (int j = 0; j < 4; ++j) out[tables.three[i][j]] += a[i] * b[j];
            return out;
        };
        Eigen::Matrix<double, 10, 20> m;
        Two square[3][3];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) square[r][c] = two(e[r][0], e[c][0]) + two(e[r][1], e[c][1]) + two(e[r][2], e[c][2]);
        const Two half = (square[0][0] + square[1][1] + square[2][2]) / 2;
        for (int i = 0; i < 3; ++i) square[i][i] -= half;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) m.row(r * 3 + c) = three(square[r][0], e[0][c]) + three(square[r][1], e[1][c]) + three(square[r][2], e[2][c]);
        m.row(9) = three(two(e[0][1], e[1][2]) - two(e[0][2], e[1][1]), e[2][0]) + three(two(e[0][2], e[1][0]) - two(e[0][0], e[1][2]), e[2][1]) +
                   three(two(e[0][0], e[1][1]) - two(e[0][1], e[1][0]), e[2][2]);
        const Eigen::Matrix<double, 10, 10> b = m.leftCols<10>().partialPivLu().solve(m.rightCols<10>());
        if (!b.allFinite()) return {};
        Eigen::Matrix<double, 10, 10> action = Eigen::Matrix<double, 10, 10>::Zero();
        action.row(0) = -b.row(0), action.row(1) = -b.row(1), action.row(2) = -b.row(2);
        action.row(3) = -b.row(4), action.row(4) = -b.row(5), action.row(5) = -b.row(7);
        action(6, 0) = action(7, 1) = action(8, 3) = action(9, 6) = 1;
        const Eigen::EigenSolver<Eigen::Matrix<double, 10, 10>> eigen(action);
        std::vector<Mat3d> out;
        if (eigen.info() != Eigen::Success) return out;
        for (int i = 0; i < 10; ++i) {
            if (std::abs(eigen.eigenvalues()[i].imag()) > 1e-9) continue;
            const Eigen::Matrix<double, 10, 1> v = eigen.eigenvectors().col(i).real();
            if (std::abs(v[9]) < 1e-12) continue;
            const Eigen::Vector4d w(v[6] / v[9], v[7] / v[9], v[8] / v[9], 1);
            Mat3d found;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) found(r, c) = e[r][c] * w;
            if (found.allFinite() && found.norm() > 1e-12) out.push_back(found.normalized());
        }
        return out;
    }

    /// Segunda cámara de un par; la primera está en el origen, y la distancia entre las dos es 1.
    struct TwoView {
        Pose second;
        int inliers = 0;
        double angle = 0;  ///< Mediana, en radianes.
    };

    /// Las dos mejores explicaciones distintas del movimiento entre dos fotogramas: con
    /// una escena plana, dos encajan igual y solo las distinguen los demás fotogramas.
    std::vector<TwoView> relate(int a, int b, double focal) const {
        const std::vector<int> common = shared(a, b);
        if (common.size() < 12) return {};
        std::vector<Vec3d> p, q;
        for (int t : common) p.push_back(ray(place(t, a), focal)), q.push_back(ray(place(t, b), focal));
        const double limit = std::pow(1.5 / focal, 2);
        const auto cost = [&](const Mat3d& e, int* good) {
            double sum = 0;
            int count = 0;
            for (size_t i = 0; i < p.size(); ++i) {
                const Vec3d u = e * p[i], v = e.transpose() * q[i];
                const double off = q[i].dot(u), d = off * off / (u.head<2>().squaredNorm() + v.head<2>().squaredNorm() + 1e-30);
                sum += std::min(d, limit), count += d < limit;
            }
            if (good) *good = count;
            return sum;
        };
        struct Found {
            Mat3d e;
            double cost;
        };
        std::vector<Found> best;
        Random random(0xca3e7a, uint64_t(a) * 100003 + uint64_t(b));
        int needed = 250;
        for (int attempt = 0; attempt < needed; ++attempt) {
            std::array<size_t, 5> pick{};
            for (size_t k = 0; k < 5;) {
                pick[k] = size_t(random.unit() * double(p.size()));
                if (std::find(pick.begin(), pick.begin() + std::ptrdiff_t(k), pick[k]) == pick.begin() + std::ptrdiff_t(k)) ++k;
            }
            std::array<Vec3d, 5> u, v;
            for (size_t k = 0; k < 5; ++k) u[k] = p[pick[k]], v[k] = q[pick[k]];
            for (const Mat3d& e : fivePoints(u, v)) {
                int good = 0;
                const double c = cost(e, &good);
                if (best.size() < 24 || c < best.back().cost) {
                    best.insert(std::upper_bound(best.begin(), best.end(), c, [](double x, const Found& f) { return x < f.cost; }), {e, c});
                    if (best.size() > 24) best.pop_back();
                }
                const double all = std::pow(double(good) / double(p.size()), 5);
                if (all > 1e-9) needed = std::clamp(int(std::log(1e-3) / std::log1p(-std::min(all, 0.999))) + 1, std::min(needed, 40), needed);
            }
        }
        std::vector<TwoView> out;
        for (const Found& f : best) {
            if (out.size() == 2 || f.cost > best.front().cost * 1.5 + 0.03 * limit * double(p.size())) break;
            const TwoView view = split(f.e, p, q, focal);
            if (view.inliers < 12) continue;
            const bool repeated = std::any_of(out.begin(), out.end(), [&](const TwoView& o) {
                return Eigen::AngleAxisd(Mat3d(o.second.rotation * view.second.rotation.transpose())).angle() < 0.03 && o.second.center.dot(view.second.center) > 0.95;
            });
            if (!repeated) out.push_back(view);
        }
        return out;
    }

    /// De las cuatro posturas de una matriz esencial, la que deja los puntos delante de las dos cámaras.
    static TwoView split(const Mat3d& e, const std::vector<Vec3d>& p, const std::vector<Vec3d>& q, double focal) {
        const Eigen::JacobiSVD<Mat3d> svd(e, Eigen::ComputeFullU | Eigen::ComputeFullV);
        Mat3d u = svd.matrixU(), v = svd.matrixV(), w;
        if (u.determinant() < 0) u.col(2) *= -1;
        if (v.determinant() < 0) v.col(2) *= -1;
        w << 0, -1, 0, 1, 0, 0, 0, 0, 1;
        TwoView best;
        const double limit = std::pow(2 / focal, 2);
        for (int k = 0; k < 4; ++k) {
            const Mat3d r = k & 1 ? Mat3d(u * w * v.transpose()) : Mat3d(u * w.transpose() * v.transpose());
            const Vec3d t = k & 2 ? Vec3d(u.col(2)) : Vec3d(-u.col(2));
            TwoView view;
            view.second = {r, -r.transpose() * t};
            std::vector<double> angles;
            for (size_t i = 0; i < p.size(); ++i) {
                // Distancias a lo largo de las dos miradas en su punto más cercano.
                const Vec3d a = p[i], b = r.transpose() * q[i], c = view.second.center;
                const double aa = a.dot(a), ab = a.dot(b), bb = b.dot(b), det = aa * bb - ab * ab;
                if (det < 1e-14) continue;
                const double s = (a.dot(c) * bb - b.dot(c) * ab) / det, z = (a.dot(c) * ab - b.dot(c) * aa) / det;
                if (s <= 0 || z <= 0) continue;
                const Vec3d x = (a * s + b * z + c) / 2, y = r * (x - c);
                if (y.z() <= 0 || (y.head<2>() / y.z() - q[i].head<2>()).squaredNorm() > limit || (x.head<2>() / x.z() - p[i].head<2>()).squaredNorm() > limit) continue;
                angles.push_back(std::acos(std::clamp(ab / std::sqrt(aa * bb), -1., 1.)));
            }
            view.inliers = int(angles.size());
            view.angle = median(std::move(angles));
            if (view.inliers > best.inliers) best = view;
        }
        return best;
    }

    Model blank(double focal, bool turning) const {
        Model m;
        m.turning = turning;
        m.focal = focal;
        m.poses.resize(size_t(frames_));
        m.solved.assign(size_t(frames_), 0);
        m.points.assign(tracks_.size(), Vec3d::Zero());
        m.known.assign(tracks_.size(), 0);
        m.banned = m.known;
        return m;
    }

    struct Fit {
        double cost = kGate * kGate;  ///< Error cuadrático medio. Lo que el modelo no explica cuenta como el máximo.
        double missed = 1;            ///< Parte que no explica.
        double usual = kGate * kGate;  ///< Mediana del error cuadrático.
    };
    Fit judge(const Model& m, const std::vector<int>& window) const {
        std::vector<double> errors;
        for (size_t t = 0; t < tracks_.size(); ++t) {
            if (std::count_if(window.begin(), window.end(), [&](int f) { return sees(int(t), f); }) < 3) continue;
            for (int f : window)
                if (sees(int(t), f)) errors.push_back(m.known[t] && m.solved[size_t(f)] ? std::min(errorOf(m, int(t), f), kGate * kGate) : kGate * kGate);
        }
        if (errors.empty()) return {};
        const auto n = double(errors.size());
        Fit out;
        out.cost = std::accumulate(errors.begin(), errors.end(), 0.) / n;
        out.missed = double(std::count(errors.begin(), errors.end(), kGate * kGate)) / n;
        out.usual = median(std::move(errors));
        return out;
    }

    /// Reconstruye unos pocos fotogramas a partir de un par.
    Model startFrom(const std::vector<int>& window, const TwoView& view, double focal) const {
        Model m = blank(focal, false);
        const int a = window.front(), b = window.back();
        m.poses[size_t(b)] = view.second;
        m.solved[size_t(a)] = m.solved[size_t(b)] = 1;
        refresh(m);
        adjust(m, window, false, 10, 8);
        for (int round = 0; round < 2; ++round)
            for (int f : window)
                if (!m.solved[size_t(f)]) resect(m, f, guesses(m, f));
        polish(m, window, 30);
        return m;
    }
    /// Lo mismo para una cámara que solo gira.
    Model startTurning(const std::vector<int>& window, double focal) const {
        Model m = blank(focal, true);
        m.solved[size_t(window.front())] = 1;
        for (size_t k = 1; k < window.size(); ++k) {
            const int a = window[k - 1], b = window[k];
            const std::vector<int> common = shared(a, b);
            if (common.size() < 6) break;
            std::vector<Vec3d> p, q;
            for (int t : common) p.push_back(ray(place(t, a), focal).normalized()), q.push_back(ray(place(t, b), focal).normalized());
            const double limit = std::pow(kGate / focal, 2);
            const auto fit = [&](const std::vector<size_t>& use) {
                Mat3d h = Mat3d::Zero();
                for (size_t i : use) h += q[i] * p[i].transpose();
                const Eigen::JacobiSVD<Mat3d> svd(h, Eigen::ComputeFullU | Eigen::ComputeFullV);
                Mat3d fix = Mat3d::Identity();
                fix(2, 2) = (svd.matrixU() * svd.matrixV().transpose()).determinant() < 0 ? -1 : 1;
                return Mat3d(svd.matrixU() * fix * svd.matrixV().transpose());
            };
            Random random(0x707, uint64_t(b));
            Mat3d best = Mat3d::Identity();
            double bestCost = std::numeric_limits<double>::max();
            const auto consider = [&](const Mat3d& r) {
                double sum = 0;
                for (size_t i = 0; i < p.size(); ++i) sum += std::min((r * p[i] - q[i]).squaredNorm(), limit);
                if (sum < bestCost) best = r, bestCost = sum;
            };
            for (int attempt = 0; attempt < 60; ++attempt) {
                const auto i = size_t(random.unit() * double(p.size())), j = size_t(random.unit() * double(p.size()));
                if (i != j) consider(fit({i, j}));
            }
            std::vector<size_t> good;
            for (size_t i = 0; i < p.size(); ++i)
                if ((best * p[i] - q[i]).squaredNorm() < limit) good.push_back(i);
            if (good.size() >= 3) consider(fit(good));
            m.poses[size_t(b)].rotation = best * m.poses[size_t(a)].rotation;
            m.solved[size_t(b)] = 1;
        }
        // Con una focal equivocada, el error acumulado es grande: se empieza con manga ancha.
        parallelFor(tracks_.size(), 16, [&](size_t t) {
            Vec3d sum = Vec3d::Zero();
            int count = 0;
            for (int f : window)
                if (m.solved[size_t(f)] && sees(int(t), f)) sum += m.poses[size_t(f)].rotation.transpose() * ray(place(int(t), f), focal).normalized(), ++count;
            if (count >= 2) m.points[t] = sum.normalized(), m.known[t] = 1;
        });
        adjust(m, window, fixedFocal_ <= 0, 40, 20);
        polish(m, window, 20);
        return m;
    }

    /// Descarta los puntos que encajan bastante peor que los demás: algo que se mueve
    /// despacio puede parecer quieto a otra distancia, y arrastra a la cámara.
    void ban(Model& m) const {
        std::vector<double> errors(tracks_.size(), 0), some;
        for (size_t t = 0; t < tracks_.size(); ++t) {
            if (!m.known[t]) continue;
            int count = 0;
            for (int f = std::max(tracks_[t].first, 0); f < std::min(tracks_[t].end(), frames_); ++f)
                if (m.solved[size_t(f)]) errors[t] += std::min(errorOf(m, int(t), f), kGate * kGate), ++count;
            errors[t] /= std::max(count, 1);
            some.push_back(errors[t]);
        }
        const double limit = 5 * std::max(median(std::move(some)), 0.01);
        for (size_t t = 0; t < tracks_.size(); ++t)
            if (errors[t] > limit) m.banned[t] = 1, m.known[t] = 0;
    }

    void polish(Model& m, const std::vector<int>& list, int steps) const {
        for (int round = 0; round < 2; ++round) {
            refresh(m);
            adjust(m, list, fixedFocal_ <= 0, 2 * kGate, steps);
        }
        refresh(m);
    }

    // ---------------------------------------------------------- Toda la toma

    /// Fotogramas repartidos según lo que se mueve la imagen, para no repetir trabajo.
    std::vector<int> chooseKeys(int first, int last) const {
        std::vector<double> way{0};
        for (int f = first; f < last; ++f) way.push_back(way.back() + motion(f, f + 1) + 0.02);
        const int count = last - first + 1;
        const int wanted = std::clamp(int(way.back() / (0.02 * diagonal_)) + 1, std::min(count, 12), std::min(count, 80));
        std::vector<int> keys{first};
        for (int k = 1; k < wanted; ++k) {
            const double goal = way.back() * k / (wanted - 1);
            const int f = first + int(std::lower_bound(way.begin(), way.end() - 1, goal) - way.begin());
            if (f > keys.back()) keys.push_back(f);
        }
        if (keys.back() != last) keys.push_back(last);
        // Entre dos seguidos tiene que quedar a la vista más de la mitad de los puntos.
        for (size_t k = 0; k + 1 < keys.size() && keys.size() < 200;) {
            if (keys[k + 1] - keys[k] > 1 && shared(keys[k], keys[k + 1]).size() * 2 < seen_[size_t(keys[k])].size()) keys.insert(keys.begin() + std::ptrdiff_t(k) + 1, (keys[k] + keys[k + 1]) / 2);
            else ++k;
        }
        return keys;
    }

    /// Tramos de la toma por los que empezar, de mejor a peor: con muchos puntos en común y vistos desde sitios distintos.
    std::vector<Pair> chooseWindows(const std::vector<int>& keys) const {
        std::vector<Pair> pairs;
        const int count = int(keys.size()), stride = std::max(count / 10, 1);
        for (int i = 0; i < count; i += stride) {
            int added = 0;
            for (int j = count - 1; j > i && added < 6; j -= std::max((count - i) / 8, 1)) {
                const size_t common = shared(keys[size_t(i)], keys[size_t(j)]).size();
                if (common < 15 || common * 4 < seen_[size_t(keys[size_t(i)])].size()) continue;
                pairs.push_back({i, j}), ++added;
            }
        }
        std::vector<double> score(pairs.size(), 0);
        const double focal = fixedFocal_ > 0 ? fixedFocal_ : usualFocal();
        parallelFor(pairs.size(), 1, [&](size_t k) {
            check();
            const auto views = relate(keys[size_t(pairs[k].a)], keys[size_t(pairs[k].b)], focal);
            if (!views.empty()) score[k] = std::min(double(views[0].inliers), 150.) * std::min(views[0].angle * 180 / kPi, 8.);
        });
        std::vector<size_t> order(pairs.size());
        std::iota(order.begin(), order.end(), size_t(0));
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return score[a] > score[b]; });
        std::vector<Pair> out;
        for (size_t k : order) {
            if (out.size() == 3 || score[k] <= 0) break;
            const Pair p = pairs[k];
            const bool similar = std::any_of(out.begin(), out.end(), [&](const Pair& o) { return std::min(o.b, p.b) - std::max(o.a, p.a) > (p.b - p.a) * 2 / 3; });
            if (!similar) out.push_back(p);
        }
        return out;
    }

    /// Añade los fotogramas que faltan de `list`, del más cercano a lo resuelto al más lejano.
    void grow(Model& m, const std::vector<int>& list) const {
        for (int pass = 0; pass < 3; ++pass) {
            size_t since = 0, solved = size_t(std::count(m.solved.begin(), m.solved.end(), char(1)));
            const size_t before = solved;
            std::vector<int> waiting;
            for (int f : list)
                if (!m.solved[size_t(f)]) waiting.push_back(f);
            while (!waiting.empty()) {
                check();
                const auto distance = [&](int f) {
                    for (int d = 1; d < frames_; ++d)
                        if ((f - d >= 0 && m.solved[size_t(f - d)]) || (f + d < frames_ && m.solved[size_t(f + d)])) return d;
                    return frames_;
                };
                size_t next = 0;
                int closest = frames_ + 1;
                for (size_t k = 0; k < waiting.size(); ++k)
                    if (const int d = distance(waiting[k]); d < closest) closest = d, next = k;
                const int f = waiting[next];
                waiting.erase(waiting.begin() + std::ptrdiff_t(next));
                if (!resect(m, f, guesses(m, f))) continue;
                ++solved, ++since;
                refresh(m);
                if (since * 5 >= solved || since >= 8) adjust(m, list, fixedFocal_ <= 0, 2 * kGate, 6), since = 0;
            }
            if (since) polish(m, list, 10);
            if (solved == before || solved == list.size()) break;
        }
    }

    /// El tramo más largo sin cortes: a los dos lados de uno no hay puntos en común.
    Pair longestShot() const {
        Pair best{0, 0};
        int start = 0;
        for (int f = 1; f <= frames_; ++f) {
            if (f < frames_ && shared(f - 1, f).size() >= 8) continue;
            if (f - 1 - start > best.b - best.a) best = {start, f - 1};
            start = f;
        }
        return best;
    }

    std::string solve(CameraSolution& out) {
        if (frames_ < 3) return "La toma es demasiado corta: hacen falta al menos 3 fotogramas";
        const Pair shot = longestShot();
        if (shot.b - shot.a < 2) return "No hay bastantes puntos que seguir: la imagen tiene poco detalle, está muy borrosa o se mueve demasiado deprisa";
        double moved = 0;
        for (int k = 1; k <= 8; ++k)
            if (const int f = shot.a + (shot.b - shot.a) * k / 8; f > shot.a && shared(shot.a, f).size() >= 8) moved = std::max(moved, motion(shot.a, f));
        if (moved < 0.002 * diagonal_ && shared(shot.a, shot.b).size() >= 8) return "La cámara no se mueve: sin movimiento no se puede deducir nada de la escena";

        const std::vector<int> keys = chooseKeys(shot.a, shot.b);
        std::vector<Pair> windows = chooseWindows(keys);
        const bool onlyTurning = windows.empty();
        if (onlyTurning) {
            // Sin ninguna pareja que sirva, queda probar si la cámara solo gira.
            int end = 1;
            while (end + 1 < int(keys.size()) && shared(keys[0], keys[size_t(end) + 1]).size() >= 15) ++end;
            windows.push_back({0, end});
        }
        std::vector<double> focals{fixedFocal_};
        if (fixedFocal_ <= 0) {
            focals.clear();
            for (double fov : {13., 19., 27., 36., 47., 60., 76.}) focals.push_back(focalOfFov(fov, height_));
        }
        Model best;
        double bestCost = kGate * kGate;
        for (const Pair& w : windows) {
            std::vector<int> window;
            for (int k = 0, n = std::min(w.b - w.a, 9); k <= n; ++k) window.push_back(keys[size_t(w.a + (w.b - w.a) * k / std::max(n, 1))]);
            std::vector<Model> tries(focals.size() * 3);
            std::vector<Fit> fits(tries.size());
            parallelFor(tries.size(), 1, [&](size_t k) {
                check();
                const double focal = focals[k / 3];
                if (k % 3 == 2) tries[k] = startTurning(window, focal);
                else if (!onlyTurning) {
                    const auto views = relate(window.front(), window.back(), focal);
                    if (views.size() <= k % 3) return;
                    tries[k] = startFrom(window, views[k % 3], focal);
                } else return;
                const double fov = fovOfFocal(tries[k].focal, height_);
                if (fixedFocal_ <= 0 && (fov < 3 || fov > 130)) return;
                fits[k] = judge(tries[k], window);
            });
            size_t solid = 0, turning = 2;
            for (size_t k = 0; k < tries.size(); ++k)
                if (size_t& top = k % 3 == 2 ? turning : solid; fits[k].cost < fits[top].cost) top = k;
            // Si girar basta para explicar lo que se ve, el resto es ruido. Lo que se mueve
            // por su cuenta a veces encaja en una cámara que se desplaza un poco, pero no todo.
            const Fit &r = fits[turning], &d = fits[solid];
            const bool turns = r.cost < d.cost * 1.25 + 0.01 || (r.usual < d.usual * 1.3 + 0.002 && r.cost < 2 * d.cost + 0.02 && r.missed < 0.5 && d.missed + 0.01 > 0.4 * r.missed);
            const size_t top = turns ? turning : solid;
            if (tries[top].poses.empty()) continue;
            // Un tramo con desplazamiento siempre dice más que uno en el que solo gira.
            const double cost = fits[top].cost;
            if (cost > 0.75 * kGate * kGate) continue;
            if (best.poses.empty() || (best.turning && !turns) || (turns == best.turning && cost < bestCost)) bestCost = cost, best = std::move(tries[top]);
            if (!best.turning && bestCost < 0.5 * kGate * kGate) break;
        }
        if (best.poses.empty())
            return kNoMotion;

        Model& m = best;
        grow(m, keys);
        for (int round = 0; round < 3; ++round) ban(m), polish(m, keys, 25);
        std::vector<int> all;
        for (int f = shot.a; f <= shot.b; ++f) all.push_back(f);
        fill(m, all);
        ban(m);
        refresh(m);
        double doubt = 0;
        const std::vector<int>& last = all.size() <= 100 ? all : keys;
        adjust(m, last, fixedFocal_ <= 0, kGate, 25, &doubt);
        refresh(m);
        // Con las cámaras definitivas, cada fotograma se ajusta una vez más a los mismos puntos.
        if (all.size() > 100) fill(m, all), refresh(m);
        size_t seen = 0, explained = 0;
        for (int f : all) {
            seen += seen_[size_t(f)].size();
            if (m.solved[size_t(f)]) explained += size_t(std::count_if(seen_[size_t(f)].begin(), seen_[size_t(f)].end(), [&](int t) { return m.known[size_t(t)]; }));
        }
        if (explained * 5 < seen) return kNoMotion;
        report(m, out);
        out.focalUnsure = doubt > 0.08;
        return {};
    }

    /// Resuelve cada fotograma por separado con los puntos ya situados.
    void fill(Model& m, const std::vector<int>& list) const {
        for (int pass = 0; pass < 3; ++pass) {
            std::vector<Pose> poses = m.poses;
            std::vector<char> solved = m.solved;
            parallelFor(list.size(), 4, [&](size_t k) {
                check();
                const auto f = size_t(list[k]);
                std::vector<Match> matches;
                std::vector<int> use;
                for (int t : seen_[f])
                    if (m.known[size_t(t)]) use.push_back(int(matches.size())), matches.push_back({m.points[size_t(t)], place(t, int(f))});
                std::vector<Pose> starts = m.solved[f] ? std::vector<Pose>{m.poses[f]} : guesses(m, int(f));
                if (matches.size() < 6) return;
                double top = std::numeric_limits<double>::max();
                for (Pose& c : starts) {
                    aim(c, m.focal, m.turning, matches, use, true, 30);
                    size_t good = 0;
                    double sum = 0;
                    for (const Match& o : matches) {
                        const double e = errorOf(c, m.focal, o.point, o.at);
                        good += e < kGate * kGate, sum += std::min(e, kGate * kGate);
                    }
                    if (good >= 6 && good * 2 >= matches.size() && sum < top) top = sum, poses[f] = c, solved[f] = 1;
                }
            });
            m.poses = std::move(poses);
            const bool more = solved != m.solved;
            m.solved = std::move(solved);
            if (!more) break;
            refresh(m);
        }
    }

    void report(const Model& m, CameraSolution& out) const {
        out.focal = m.focal;
        out.onlyTurns = m.turning;
        std::vector<double> sums(size_t(frames_), 0), counts = sums, angles;
        std::vector<SolvedPoint> points;
        std::vector<double> pointAngles;
        for (size_t t = 0; t < tracks_.size(); ++t) {
            if (!m.known[t]) continue;
            double sum = 0;
            int count = 0, first = -1, last = -1;
            for (int f = std::max(tracks_[t].first, 0); f < std::min(tracks_[t].end(), frames_); ++f) {
                if (!m.solved[size_t(f)]) continue;
                const double e = errorOf(m, int(t), f);
                if (e >= kGate * kGate) continue;
                if (first < 0) first = f;
                last = f;
                sum += std::sqrt(e), ++count;
                sums[size_t(f)] += std::sqrt(e), counts[size_t(f)] += 1;
            }
            if (count < 3) continue;
            points.push_back({m.points[t], int(t), sum / count});
            pointAngles.push_back(m.turning ? 0 : angleBetween(m, m.points[t], first, last) * 180 / kPi);
        }
        double sum = 0, count = 0;
        for (int f = 0; f < frames_; ++f) {
            const auto i = size_t(f);
            SolvedCamera& c = out.cameras[i];
            c.solved = m.solved[i] != 0;
            c.rotation = m.poses[i].rotation, c.center = m.poses[i].center;
            c.error = counts[i] > 0 ? sums[i] / counts[i] : 0;
            sum += sums[i], count += counts[i];
        }
        out.error = count > 0 ? sum / count : 0;
        out.angle = median(pointAngles);
        // Los puntos vistos casi desde el mismo sitio ayudan a girar la cámara, pero su distancia es dudosa.
        const double least = std::min(1., out.angle / 3);
        for (size_t k = 0; k < points.size(); ++k)
            if (pointAngles[k] >= least) out.points.push_back(points[k]);
    }

    const std::vector<Track>& tracks_;
    int frames_;
    Vec2d middle_;
    double height_, diagonal_, fixedFocal_;
    std::stop_token stop_;
    std::vector<std::vector<int>> seen_;  ///< Tracks visibles en cada fotograma.
};

}  // namespace

double fovOfFocal(double focal, double height) { return 2 * std::atan(height / 2 / focal) * 180 / kPi; }
double focalOfFov(double degrees, double height) { return height / 2 / std::tan(degrees * kPi / 360); }

bool CameraSolution::project(int frame, const Vec3d& position, Vec2d& pixel) const {
    const SolvedCamera& c = cameras[size_t(frame)];
    const Vec3d p = c.rotation * (position - c.center);
    if (!(p.z() > 0)) return false;
    pixel = Vec2d(width / 2 + focal * p.x() / p.z(), height / 2 + focal * p.y() / p.z());
    return true;
}

CameraSolution solveCamera(const std::vector<Track>& tracks, int frames, double width, double height, double focal, const std::stop_token& stop) {
    try {
        CameraSolution out = Solver(tracks, frames, width, height, focal, stop).run();
        if (out.focalUnsure) {
            // Cualquier focal sirve, así que mejor una corriente que una al azar.
            CameraSolution usual = Solver(tracks, frames, width, height, focalOfFov(kUsualFov, height), stop).run();
            usual.focalUnsure = true;
            if (usual.problem.empty() && usual.error < 1.1 * out.error + 0.02) return usual;
        }
        return out;
    } catch (const Stopped&) {
        CameraSolution out;
        out.problem = "Cálculo interrumpido";
        out.cameras.resize(size_t(std::max(frames, 0)));
        return out;
    }
}

bool placeSolution(CameraSolution& s, double distance, bool findGround) {
    std::vector<size_t> solved;
    for (size_t f = 0; f < s.cameras.size(); ++f)
        if (s.cameras[f].solved) solved.push_back(f);
    if (solved.empty()) return false;
    Vec3d up = Vec3d::Zero(), side = Vec3d::Zero(), eye = Vec3d::Zero();
    for (size_t f : solved) up += s.cameras[f].up(), side += s.cameras[f].right(), eye += s.cameras[f].center / double(solved.size());
    up = up.norm() > 1e-6 ? Vec3d(up.normalized()) : s.cameras[solved[0]].up();
    side = side.norm() > 1e-6 ? Vec3d(side.normalized()) : s.cameras[solved[0]].right();

    // Una cámara sin inclinar gira en horizontal: lo vertical es lo perpendicular a su derecha en todos los fotogramas.
    Mat3d sweep = Mat3d::Zero();
    for (size_t f : solved) sweep += s.cameras[f].right() * s.cameras[f].right().transpose() / double(solved.size());
    const Eigen::SelfAdjointEigenSolver<Mat3d> flat(sweep);
    if (const Vec3d v = flat.eigenvectors().col(0); flat.eigenvalues()[1] > std::max(0.01, 8 * flat.eigenvalues()[0]) && std::abs(v.dot(up)) > 0.5) up = v.dot(up) < 0 ? Vec3d(-v) : v;

    std::vector<double> distances;
    for (const SolvedPoint& p : s.points) distances.push_back((p.position - eye).norm());
    const double usual = std::max(median(std::move(distances)), 1e-12), scale = s.onlyTurns || s.points.empty() ? distance : distance / usual;

    // El suelo es el plano con más puntos por debajo de la cámara, entre los que no están muy inclinados.
    bool ground = false;
    double level = 0;
    std::vector<Vec3d> on;
    if (findGround && !s.onlyTurns && s.points.size() >= 12) {
        const size_t n = s.points.size();
        const double thick = 0.012 * usual;
        Random random(0x9f1, n);
        // Ejes de los puntos que están en un plano, del más corto al más largo.
        const auto spreadOf = [&](const Vec3d& d, double height, double margin, Vec3d& mean) {
            on.clear();
            mean.setZero();
            for (const SolvedPoint& p : s.points)
                if (std::abs(d.dot(p.position) - height) < margin) on.push_back(p.position), mean += p.position;
            mean /= double(std::max<size_t>(on.size(), 1));
            Mat3d spread = Mat3d::Zero();
            for (const Vec3d& p : on) spread += (p - mean) * (p - mean).transpose();
            return Eigen::SelfAdjointEigenSolver<Mat3d>(spread);
        };
        double best = 0;
        Vec3d normal = up, mean;
        for (int attempt = 0; attempt < 3000; ++attempt) {
            const auto pick = [&] { return Vec3d(s.points[size_t(random.unit() * double(n))].position); };
            const Vec3d a = pick(), b = pick(), c = pick();
            Vec3d d = (b - a).cross(c - a);
            if (d.norm() < 1e-4 * usual * usual) continue;
            d.normalize();
            if (d.dot(up) < 0) d = -d;
            const double lean = d.dot(up);
            if (lean < 0.35 || std::abs(d.dot(side)) > 0.4 || d.dot(eye - a) < 0.05 * usual) continue;
            size_t count = 0, below = 0;
            for (const SolvedPoint& p : s.points) {
                const double h = d.dot(p.position - a);
                count += std::abs(h) < thick, below += h < -3 * thick;
            }
            // Debajo del suelo no debería haber nada.
            const double score = (double(count) - 0.7 * double(below)) * (0.6 + 0.4 * lean);
            if (score <= best) continue;
            // Una fila de puntos, como el borde de una pared, no dice cómo está inclinado.
            const auto axes = spreadOf(d, d.dot(a), thick, mean);
            if (axes.eigenvalues()[1] < 0.06 * axes.eigenvalues()[2]) continue;
            best = score, normal = d, level = d.dot(a);
        }
        if (best > std::max(8., 0.05 * double(n))) {
            ground = true;
            // Cada vez más fino, para soltar lo que solo pasaba cerca.
            for (const double part : {1., 1., 0.5, 0.25, 0.25}) {
                const std::vector<Vec3d> before = on;
                const auto axes = spreadOf(normal, level, part * thick, mean);
                if (on.size() < 8 || axes.eigenvalues()[1] < 0.06 * axes.eigenvalues()[2]) {
                    on = before;
                    break;
                }
                const Vec3d d = axes.eigenvectors().col(0);
                if (std::abs(d.dot(normal)) < 0.9) break;
                normal = d.dot(normal) < 0 ? Vec3d(-d) : d;
                level = normal.dot(mean);
            }
            up = normal;
        }
    }
    Vec3d ahead = s.cameras[solved[0]].forward();
    ahead -= up * up.dot(ahead);
    if (ahead.norm() < 1e-3) ahead = s.cameras[solved[0]].up() - up * up.dot(s.cameras[solved[0]].up());
    ahead.normalize();
    Mat3d turn;
    turn.row(0) = ahead.cross(up).transpose(), turn.row(1) = up.transpose(), turn.row(2) = -ahead.transpose();

    Vec3d origin = Vec3d::Zero();
    if (!s.onlyTurns && !s.points.empty()) {
        std::array<std::vector<double>, 3> axis;
        const auto add = [&](const Vec3d& p) {
            const Vec3d q = turn * p;
            for (size_t k = 0; k < 3; ++k) axis[k].push_back(q[Eigen::Index(k)]);
        };
        if (ground)
            for (const Vec3d& p : on) add(p);
        else
            for (const SolvedPoint& p : s.points) add(p.position);
        std::sort(axis[1].begin(), axis[1].end());
        // Sin suelo, casi todos los puntos quedan por encima de Y=0.
        origin = Vec3d(median(axis[0]), ground ? level : axis[1][axis[1].size() / 20], median(axis[2]));
    }
    for (SolvedCamera& c : s.cameras) {
        c.center = (turn * c.center - origin) * scale;
        c.rotation = (c.rotation * turn.transpose()).eval();
    }
    for (SolvedPoint& p : s.points) p.position = (turn * p.position - origin) * scale;
    return ground;
}

}  // namespace ff
