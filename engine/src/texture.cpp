#include "ff/texture.h"

#include "ff/files.h"
#include "ff/mesh_ops.h"
#include "parallel.h"

#include <Eigen/Eigenvalues>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <stdexcept>
#include <tuple>

namespace ff {
namespace {

constexpr float kPiF = float(kPi);
constexpr std::string_view kU = "uv_u", kV = "uv_v", kOrigin = "uv_origin";

/// Lo que hay en las tres columnas depende de la proyección, que va en el
/// tercer valor de la última: 1, plana; 2, cilindro; 3, esfera; 0, ninguna.
enum Kind { None, Flat, Cylinder, Sphere };

/// Hacia dónde crecen las coordenadas en una cara que mira a cada lado, vista de frente.
void faceAxes(const Vec3& normal, Vec3& u, Vec3& v) {
    int axis = 0;
    normal.cwiseAbs().maxCoeff(&axis);
    const float side = normal[axis] < 0 ? -1.f : 1.f;
    u = axis == 0 ? Vec3(0, 0, -side) : axis == 1 ? Vec3(1, 0, 0) : Vec3(side, 0, 0);
    v = axis == 1 ? Vec3(0, 0, -side) : Vec3(0, 1, 0);
}

Vec3 polygonNormal(const std::vector<Vec3>& p, std::span<const int32_t> prim) {
    Vec3 n = Vec3::Zero();
    for (size_t k = 1; k + 1 < prim.size(); ++k)
        n += (p[size_t(prim[k])] - p[size_t(prim[0])]).cross(p[size_t(prim[k + 1])] - p[size_t(prim[0])]);
    return n;
}

struct Entry {
    std::filesystem::path path;
    std::string bytes, name;
    std::shared_ptr<const Texture> kept;
    std::weak_ptr<const Texture> seen;
};

/// Todas las imágenes del programa.
struct Library {
    static constexpr size_t kKept = size_t(256) << 20;
    std::mutex mutex;
    std::vector<Entry> entries;
    std::map<std::tuple<std::string, int64_t, uintmax_t>, int32_t> files;
    std::map<std::string, int32_t> embedded;
    size_t held = 0;

    static Library& shared() {
        static Library library;
        return library;
    }
    void keep(Entry& e, std::shared_ptr<const Texture> t) {
        const size_t size = t->byteSize();
        if (held + size > kKept) {
            // Las que nadie está usando se vuelven a leer si hacen falta.
            for (Entry& other : entries) other.kept.reset();
            held = 0;
        }
        held += size;
        e.seen = t;
        e.kept = std::move(t);
    }
};

bool isBright(std::string_view bytes) { return bytes.starts_with("#?") || bytes.starts_with("\x76\x2f\x31\x01"); }

std::shared_ptr<const Texture> loadTexture(const std::filesystem::path& path) {
    const std::string bytes = readFile(path);
    if (isBright(bytes)) return std::make_shared<const Texture>(loadPicture(path));
    return std::make_shared<const Texture>(decodeImage(bytes, toUtf8(path)));
}

}  // namespace

namespace textures {

int32_t add(const std::filesystem::path& path) {
    std::error_code error;
    auto absolute = std::filesystem::weakly_canonical(path, error);
    if (error) absolute = path;
    const auto time = std::filesystem::last_write_time(path, error);
    const int64_t stamp = error ? 0 : int64_t(time.time_since_epoch().count());
    const uintmax_t size = std::filesystem::file_size(path, error);
    const std::tuple key(toUtf8(absolute), stamp, error ? 0 : size);
    Library& l = Library::shared();
    {
        const std::lock_guard lock(l.mutex);
        if (const auto it = l.files.find(key); it != l.files.end() && std::filesystem::exists(path, error)) return it->second;
    }
    auto texture = loadTexture(path);
    const std::lock_guard lock(l.mutex);
    const auto [it, isNew] = l.files.try_emplace(key, int32_t(l.entries.size() + 1));
    if (isNew) {
        l.entries.push_back({absolute, {}, toUtf8(path), nullptr, {}});
        l.keep(l.entries.back(), std::move(texture));
    }
    return it->second;
}

int32_t add(std::string bytes, const std::string& name) {
    Library& l = Library::shared();
    {
        const std::lock_guard lock(l.mutex);
        if (const auto it = l.embedded.find(bytes); it != l.embedded.end()) return it->second;
    }
    auto texture = std::make_shared<const Texture>(decodeImage(bytes, name));
    const std::lock_guard lock(l.mutex);
    const auto [it, isNew] = l.embedded.try_emplace(bytes, int32_t(l.entries.size() + 1));
    if (isNew) {
        l.entries.push_back({{}, std::move(bytes), name, nullptr, {}});
        l.keep(l.entries.back(), std::move(texture));
    }
    return it->second;
}

int32_t addFlipped(const std::filesystem::path& path) {
    Image im = loadImage(path);
    for (size_t i = 1; i < im.rgba.size(); i += 4) im.rgba[i] = uint8_t(255 - im.rgba[i]);
    return add(encodePng(im), toUtf8(path));
}

int32_t addOpaque(int32_t id) {
    const auto t = get(id);
    if (!t || !t->hasAlpha()) return id;
    Image im = t->image();
    for (size_t i = 3; i < im.rgba.size(); i += 4) im.rgba[i] = 255;
    return add(encodePng(im), "textura sin recortes");
}

bool isNormalMap(int32_t id) {
    const auto t = get(id);
    if (!t) return false;
    double sum[3] = {};
    const auto& rgba = t->image().rgba;
    for (size_t i = 0; i < rgba.size(); ++i)
        if (i % 4 < 3) sum[i % 4] += rgba[i];
    const double n = double(rgba.size()) / 4;
    return sum[2] / n > 180 && std::abs(sum[0] / n - 128) < 30 && std::abs(sum[1] / n - 128) < 30;
}

std::shared_ptr<const Texture> get(int32_t id) {
    Library& l = Library::shared();
    const std::lock_guard lock(l.mutex);
    if (id < 1 || size_t(id) > l.entries.size()) return nullptr;
    Entry& e = l.entries[size_t(id - 1)];
    if (e.kept) return e.kept;
    if (auto t = e.seen.lock()) return t;
    try {
        auto t = e.path.empty() ? std::make_shared<const Texture>(decodeImage(e.bytes, e.name)) : loadTexture(e.path);
        l.keep(e, t);
        return t;
    } catch (const std::runtime_error&) {
        return nullptr;  // el archivo se ha borrado mientras se usaba: se ve el color liso
    }
}

Source source(int32_t id) {
    Library& l = Library::shared();
    std::filesystem::path path;
    {
        const std::lock_guard lock(l.mutex);
        if (id < 1 || size_t(id) > l.entries.size()) throw std::runtime_error("La imagen de un material ya no existe");
        const Entry& e = l.entries[size_t(id - 1)];
        if (e.path.empty()) return {{}, e.bytes};
        path = e.path;
    }
    return {path, readFile(path)};
}

}  // namespace textures

Texture::Texture(Image image) : width_(image.width), height_(image.height), image_(std::move(image)) {
    for (size_t i = 3; i < image_.rgba.size() && !hasAlpha_; i += 4) hasAlpha_ = image_.rgba[i] < 250;
}

Texture::Texture(const Picture& p) : width_(p.width), height_(p.height), light_(p.color.size()) {
    for (size_t i = 0; i < light_.size(); ++i) {
        const Vec3 c = p.color[i].head<3>().cwiseMax(0.f).cwiseMin(1e18f);
        const float most = c.maxCoeff();
        if (!(most > 1e-30f)) continue;
        int exponent;
        const float scale = std::frexp(most, &exponent) * 256 / most;
        const auto byte = [&](float v) { return uint32_t(std::clamp(int(v * scale), 0, 255)); };
        light_[i] = byte(c.x()) | byte(c.y()) << 8 | byte(c.z()) << 16 | uint32_t(exponent + 128) << 24;
    }
}

Vec3 Texture::light(int x, int y) const {
    const size_t i = size_t(y) * size_t(width_) + size_t(x);
    if (light_.empty()) return toLinear(Vec3(image_.rgba[4 * i], image_.rgba[4 * i + 1], image_.rgba[4 * i + 2]) / 255);
    const uint32_t v = light_[i];
    if (v >> 24 == 0) return Vec3::Zero();
    const float scale = std::ldexp(1.f, int(v >> 24) - 136);
    return Vec3(float(v & 255) + 0.5f, float(v >> 8 & 255) + 0.5f, float(v >> 16 & 255) + 0.5f) * scale;
}

const Image& Texture::image() const {
    if (light_.empty()) return image_;
    std::call_once(shown_, [&] {
        image_ = {width_, height_, std::vector<uint8_t>(light_.size() * 4, 255)};
        parallelFor(size_t(height_), 16, [&](size_t y) {
            for (int x = 0; x < width_; ++x) {
                const Vec3 c = toDisplay(light(x, int(y)).cwiseMin(1.f)) * 255;
                for (int k = 0; k < 3; ++k) image_.rgba[4 * (y * size_t(width_) + size_t(x)) + size_t(k)] = uint8_t(std::lround(c[k]));
            }
        });
    });
    return image_;
}

size_t Texture::byteSize() const { return size_t(width_) * size_t(height_) * 4; }

namespace {

float place(float c, int n, int& first, int& second) {
    c -= std::floor(c);
    if (!(c >= 0 && c < 1)) c = 0;
    const float x = c * float(n) - 0.5f, whole = std::floor(x);
    first = (int(whole) + n) % n;
    second = (first + 1) % n;
    return x - whole;
}

}  // namespace

float Texture::alpha(const Vec2& uv) const {
    if (!hasAlpha_) return 1;
    int x0, x1, y0, y1;
    const float a = place(uv.x(), width_, x0, x1), b = place(1 - uv.y(), height_, y0, y1);
    const auto read = [&](int x, int y) { return float(image_.pixel(x, y)[3]); };
    return ((read(x0, y0) * (1 - a) + read(x1, y0) * a) * (1 - b) + (read(x0, y1) * (1 - a) + read(x1, y1) * a) * b) / 255;
}

Vec3 Texture::sample(const Vec2& uv) const {
    const Image& shown = image();
    int x0, x1, y0, y1;
    const float a = place(uv.x(), width_, x0, x1), b = place(1 - uv.y(), height_, y0, y1);
    const auto read = [&](int x, int y) {
        const uint8_t* p = shown.pixel(x, y);
        return Vec3(p[0], p[1], p[2]);
    };
    return ((read(x0, y0) * (1 - a) + read(x1, y0) * a) * (1 - b) + (read(x0, y1) * (1 - a) + read(x1, y1) * a) * b) / 255;
}

float Texture::level(const Vec2& uv) const { return sample(uv).dot(Vec3(0.2126f, 0.7152f, 0.0722f)); }

TextureMap::TextureMap(const Geometry& g)
    : geometry_(g), rest_(g.points.find<Vec3>(attr::rest)), u_(g.prims.find<Vec3>(kU)), v_(g.prims.find<Vec3>(kV)),
      origin_(g.prims.find<Vec3>(kOrigin)) {
    if (!rest_) rest_ = &g.positions();
    if (!u_ || !v_) origin_ = nullptr;
}

Vec2 TextureMap::at(size_t prim, const Vec3& p) const {
    const Vec3 o = origin_ ? (*origin_)[prim] : Vec3(Vec3::Zero());
    const int kind = int(o.z());
    if (kind == None) {
        Vec3 u, v;
        faceAxes(polygonNormal(*rest_, geometry_.prim(prim)), u, v);
        return {p.dot(u), p.dot(v)};
    }
    const Vec3 &u = (*u_)[prim], &v = (*v_)[prim];
    if (kind == Flat) return {p.dot(u) + o.x(), p.dot(v) + o.y()};
    const Vec3 d = p - u;
    const float around = std::atan2(-d.z(), d.x()) / (2 * kPiF);
    if (kind == Cylinder) return {around * v.x() + o.x(), d.y() * v.y() + o.y()};
    const float length = d.norm();
    const float up = length > 0 ? std::asin(std::clamp(d.y() / length, -1.f, 1.f)) / kPiF + 0.5f : 0.5f;
    return {around * v.x() + o.x(), up * v.y() + o.y()};
}

bool TextureMap::onAxis(size_t prim, const Vec3& p) const {
    if (turnLength(prim) == 0) return false;
    const Vec3 d = p - (*u_)[prim];
    return std::hypot(d.x(), d.z()) <= 1e-5f * (d.norm() + 1e-6f);
}

float TextureMap::turnLength(size_t prim) const { return origin_ && (*origin_)[prim].z() > float(Flat) ? (*v_)[prim].x() : 0; }

void keepRest(Geometry& g) {
    if (!g.points.find<Vec3>(attr::rest)) {
        const std::vector<Vec3> now = g.positions();
        g.points.edit<Vec3>(attr::rest) = now;
    }
}

void projectTexture(Geometry& g, const ProjectionOptions& s) {
    const std::vector<Vec3> p = g.positions();
    g.points.edit<Vec3>(attr::rest) = p;
    Bounds box;
    for (int32_t v : g.vertices()) box.expand(p[size_t(v)]);
    const Vec3 center = box.center(), size = box.size().cwiseMax(1e-6f);
    auto &us = g.prims.edit<Vec3>(kU), &vs = g.prims.edit<Vec3>(kV), &origins = g.prims.edit<Vec3>(kOrigin);
    using Mode = ProjectionOptions::Mode;
    const float angle = s.turn * kPiF / 180;
    // Cuartos de vuelta exactos, para que una pared recta quede recta.
    const float c = std::abs(std::cos(angle)) < 1e-6f ? 0 : std::cos(angle), n = std::abs(std::sin(angle)) < 1e-6f ? 0 : std::sin(angle);
    for (size_t f = 0; f < g.primCount(); ++f) {
        const Vec3 normal = polygonNormal(p, g.prim(f));
        const bool cap = s.mode == Mode::Cylinder && std::abs(normal.y()) > 0.9f * normal.norm();
        if (s.mode == Mode::Sphere || (s.mode == Mode::Cylinder && !cap)) {
            const bool ball = s.mode == Mode::Sphere;
            us[f] = ball ? center : Vec3(center.x(), box.min.y(), center.z());
            vs[f] = Vec3(float(s.repeat), ball ? float(s.repeatUp) : float(s.repeatUp) / size.y(), 0);
            origins[f] = Vec3(s.move.x() + s.turn / 360 * float(s.repeat), s.move.y(), float(ball ? Sphere : Cylinder));
            continue;
        }
        Vec3 u, v;
        faceAxes(s.mode == Mode::Plane ? Vec3(Vec3::Unit(s.axis)) : normal, u, v);
        // Con el objeto ajustado, el centro de la imagen cae en el del objeto.
        const bool fit = s.fit || cap;
        u /= fit ? size.dot(u.cwiseAbs()) : s.width;
        v /= fit ? size.dot(v.cwiseAbs()) : s.height;
        const Vec3 tu = u * c - v * n, tv = u * n + v * c;
        us[f] = tu;
        vs[f] = tv;
        const float half = fit ? 0.5f : 0;
        const Vec3 from = fit ? center : Vec3(Vec3::Zero());
        origins[f] = Vec3(half - from.dot(tu) + s.move.x(), half - from.dot(tv) + s.move.y(), Flat);
    }
}

void TextureMap::piece(size_t prim, std::span<const Vec3> rests, Vec2* out) const {
    const float turn = turnLength(prim);
    Vec3 middle = Vec3::Zero();
    if (turn != 0)
        for (const Vec3& r : rests) middle += r / float(rests.size());
    const float reference = turn != 0 ? at(prim, middle).x() : 0;
    for (size_t k = 0; k < rests.size(); ++k) {
        out[k] = at(prim, rests[k]);
        if (turn == 0) continue;
        // En los polos no hay un ángulo propio: vale el del centro de la cara.
        if (onAxis(prim, rests[k])) out[k].x() = reference;
        out[k].x() -= std::round((out[k].x() - reference) / turn) * turn;
    }
}

std::vector<Vec2> cornerUvs(const Geometry& g) {
    const TextureMap map(g);
    std::vector<Vec2> out(g.vertexCount());
    parallelFor(g.primCount(), 1024, [&](size_t f) {
        std::vector<Vec3> rests;
        for (int32_t v : g.prim(f)) rests.push_back(map.rest(v));
        map.piece(f, rests, out.data() + g.primStarts()[f]);
    });
    return out;
}

void setCornerUvs(Geometry& g, std::span<const Vec2> given) {
    if (given.size() != g.vertexCount()) throw std::invalid_argument("Falta la coordenada de alguna esquina");
    const std::vector<Vec3> p = g.positions();
    std::vector<Vec2> corners(given.begin(), given.end());
    std::vector<Vec3> us, vs, origins;
    std::vector<uint8_t> twisted;
    const auto solve = [&] {
        us.assign(g.primCount(), Vec3::Zero());
        vs = origins = us;
        twisted.assign(g.primCount(), 0);
        parallelFor(g.primCount(), 256, [&](size_t f) {
            const auto prim = g.prim(f);
            const Vec2* uv = &corners[size_t(g.primStarts()[f])];
            Vec3d center = Vec3d::Zero();
            Vec2d mean = Vec2d::Zero();
            for (size_t k = 0; k < prim.size(); ++k) {
                if (!uv[k].allFinite()) return;
                center += p[size_t(prim[k])].cast<double>() / double(prim.size());
                mean += uv[k].cast<double>() / double(prim.size());
            }
            // Proyección que mejor pasa por todas las esquinas. Con tres es exacta.
            Eigen::Matrix3d m = Eigen::Matrix3d::Zero();
            Vec3d bu = Vec3d::Zero(), bv = Vec3d::Zero();
            for (size_t k = 0; k < prim.size(); ++k) {
                const Vec3d d = p[size_t(prim[k])].cast<double>() - center;
                m += d * d.transpose();
                bu += d * (double(uv[k].x()) - mean.x());
                bv += d * (double(uv[k].y()) - mean.y());
            }
            const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> eigen(m);
            Vec3d gu = Vec3d::Zero(), gv = Vec3d::Zero();
            for (int i = 0; i < 3; ++i) {
                const double size = eigen.eigenvalues()[i];
                // En una cara casi plana, lo poco que se sale del plano daría una proyección
                // inclinadísima, que en coma flotante pierde los decimales que importan.
                if (!(size > (i == 0 ? 1e-3 : 1e-12) * eigen.eigenvalues()[2]) || (i == 0 && prim.size() < 4)) continue;
                const Vec3d axis = eigen.eigenvectors().col(i);
                gu += axis * (axis.dot(bu) / size);
                gv += axis * (axis.dot(bv) / size);
            }
            us[f] = gu.cast<float>();
            vs[f] = gv.cast<float>();
            origins[f] = Vec3(float(mean.x() - center.dot(gu)), float(mean.y() - center.dot(gv)), Flat);
            if (!us[f].allFinite() || !vs[f].allFinite() || !origins[f].allFinite()) {
                us[f] = vs[f] = origins[f] = Vec3::Zero();
                return;
            }
            for (size_t k = 0; k < prim.size() && prim.size() > 3; ++k) {
                const Vec3d d = p[size_t(prim[k])].cast<double>() - center;
                if (std::abs(d.dot(gu) + mean.x() - double(uv[k].x())) + std::abs(d.dot(gv) + mean.y() - double(uv[k].y())) > 2.5e-4) twisted[f] = 1;
            }
        });
    };
    solve();
    if (std::find(twisted.begin(), twisted.end(), 1) != twisted.end()) {
        const TriMesh mesh = triangulate(g);
        std::vector<int32_t> starts{0}, vertices, source;
        std::vector<Vec2> uvs;
        size_t t = 0;
        for (size_t f = 0; f < g.primCount(); ++f) {
            const auto prim = g.prim(f);
            const Vec2* uv = &corners[size_t(g.primStarts()[f])];
            const auto close = [&] { starts.push_back(int32_t(vertices.size())), source.push_back(int32_t(f)); };
            if (!twisted[f]) {
                vertices.insert(vertices.end(), prim.begin(), prim.end());
                uvs.insert(uvs.end(), uv, uv + prim.size());
                close();
            }
            for (; t < mesh.tris.size() && size_t(mesh.sourcePrim[t]) == f; ++t) {
                if (!twisted[f]) continue;
                for (int32_t v : mesh.tris[t]) {
                    vertices.push_back(v);
                    uvs.push_back(uv[std::find(prim.begin(), prim.end(), v) - prim.begin()]);
                }
                close();
            }
        }
        AttributeTable prims = g.prims.gather(source);
        g.setTopology(std::move(starts), std::move(vertices));
        g.prims = std::move(prims);
        corners = std::move(uvs);
        solve();
    }
    g.points.edit<Vec3>(attr::rest) = p;
    g.prims.edit<Vec3>(kU) = std::move(us);
    g.prims.edit<Vec3>(kV) = std::move(vs);
    g.prims.edit<Vec3>(kOrigin) = std::move(origins);
}

}  // namespace ff
