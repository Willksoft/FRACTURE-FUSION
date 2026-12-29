#include "light_tracer.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <tbb/parallel_invoke.h>

#include <algorithm>
#include <bit>
#include <cmath>

namespace ff {
namespace {

constexpr float kIor = 1.4f;
constexpr float kForward = 0.35f;  ///< Cuánto sigue la luz de frente al chocar con el humo.

float fifth(float x) { return x * x * x * x * x; }
float power(float a, float b) { return a * a / std::max(a * a + b * b, 1e-20f); }

struct Frame {
    Vec3 x, y, z;
    explicit Frame(const Vec3& n) : z(n) {
        const float s = std::copysign(1.f, n.z()), a = -1 / (s + n.z()), b = n.x() * n.y() * a;
        x = Vec3(1 + s * n.x() * n.x() * a, s * b, -s * n.x());
        y = Vec3(b, s + n.y() * n.y() * a, -n.y());
    }
    Vec3 toLocal(const Vec3& v) const { return {v.dot(x), v.dot(y), v.dot(z)}; }
    Vec3 toWorld(const Vec3& v) const { return x * v.x() + y * v.y() + z * v.z(); }
};

/// Dirección al azar dentro de un cono; `cosine` es el coseno del borde.
Vec3 inCone(float a, float b, float cosine) {
    const float z = 1 - a * (1 - cosine), r = std::sqrt(std::max(0.f, 1 - z * z)), t = 2 * kPiF * b;
    return {r * std::cos(t), r * std::sin(t), z};
}

/// Reflexión difusa más brillo de microfacetas (GGX). Trabaja en el sistema de
/// la superficie, con Z hacia fuera.
struct Surface {
    Vec3 diffuse, f0;
    Vec3 boost = Vec3::Ones();  ///< Compensación de los rebotes entre microfacetas.
    float alpha, specular;  ///< `specular`: probabilidad de elegir el brillo.
    float edge = 1;         ///< Cuánto brilla de canto; 0 en lo que no brilla nada.

    Surface(const Material& m, const Vec3& color, float cosine)
        : Surface(color * (1 - m.metal), mix(Vec3::Constant(0.04f), color, m.metal), std::max(m.roughness * m.roughness, 0.004f), cosine) {}
    Surface(const Vec3& diffuseColor, const Vec3& facing, float rough, float cosine) : diffuse(diffuseColor), f0(facing), alpha(rough) {
        const float s = luminance(fresnel(cosine)), d = luminance(diffuse);
        specular = std::clamp(s / std::max(s + d, 1e-6f), 0.1f, 1.f);
        if (d <= 0) specular = 1;
    }
    Vec3 fresnel(float c) const {
        const float k = fifth(std::clamp(1 - c, 0.f, 1.f));
        return f0 + (Vec3::Constant(edge) - f0) * k;
    }
    float d(const Vec3& h) const {
        const float a2 = alpha * alpha, k = h.z() * h.z() * (a2 - 1) + 1;
        return a2 / (kPiF * k * k);
    }
    float lambda(const Vec3& v) const {
        const float c2 = v.z() * v.z();
        return (std::sqrt(1 + alpha * alpha * std::max(1 - c2, 0.f) / std::max(c2, 1e-9f)) - 1) / 2;
    }
    /// Luz que refleja, ya multiplicada por el coseno, y probabilidad de elegir esa dirección.
    Vec3 evaluate(const Vec3& out, const Vec3& in, float& pdf) const {
        pdf = 0;
        if (in.z() <= 0 || out.z() <= 0) return Vec3::Zero();
        const Vec3 h = (in + out).normalized();
        const Vec3 f = fresnel(out.dot(h));
        const float density = d(h), lo = lambda(out), li = lambda(in);
        pdf = specular * density / (1 + lo) / (4 * out.z()) + (1 - specular) * in.z() / kPiF;
        return f.cwiseProduct(boost) * (density / (1 + lo + li) / (4 * out.z())) + diffuse.cwiseProduct(Vec3::Ones() - f) * (in.z() / kPiF);
    }
    Vec3 choose(const Vec3& out, float a, float b, float pick) const {
        if (pick >= specular) {
            const float r = std::sqrt(a), t = 2 * kPiF * b;
            return {r * std::cos(t), r * std::sin(t), std::sqrt(std::max(0.f, 1 - a))};
        }
        // Solo microfacetas visibles desde la dirección de salida (Heitz 2018).
        const Vec3 v = Vec3(alpha * out.x(), alpha * out.y(), out.z()).normalized();
        const Frame frame(v);
        const float r = std::sqrt(a), t = 2 * kPiF * b, s = 0.5f * (1 + v.z());
        const Vec3 side = v.head<2>().squaredNorm() > 1e-12f ? Vec3(Vec3(-v.y(), v.x(), 0).normalized()) : Vec3(Vec3::UnitX());
        const Vec3 other = v.cross(side);
        const float t1 = r * std::cos(t), t2 = (1 - s) * std::sqrt(std::max(0.f, 1 - t1 * t1)) + s * r * std::sin(t);
        const Vec3 n = side * t1 + other * t2 + v * std::sqrt(std::max(0.f, 1 - t1 * t1 - t2 * t2));
        const Vec3 h = Vec3(alpha * n.x(), alpha * n.y(), std::max(n.z(), 1e-6f)).normalized();
        return h * (2 * out.dot(h)) - out;
    }
};

GlossTable makeGlossTable() {
    GlossTable table;
    for (int j = 0; j < kGlossSize; ++j)
        for (int i = 0; i < kGlossSize; ++i) {
            Material mirror;
            mirror.metal = 1;
            mirror.roughness = std::sqrt(float(j) / (kGlossSize - 1));
            const float c = std::max(float(i) / (kGlossSize - 1), 0.01f);
            const Surface surface(mirror, Vec3::Ones(), c);
            const Vec3 out(std::sqrt(1 - c * c), 0, c);
            Dice dice(uint64_t(j * kGlossSize + i), 0);
            float sum = 0;
            constexpr int kTries = 1024;
            for (int n = 0; n < kTries; ++n) {
                const float a = dice(), b = dice();
                float pdf;
                const float f = surface.evaluate(out, surface.choose(out, a, b, 0), pdf).x();
                if (pdf > 0) sum += f / pdf;
            }
            table[size_t(j * kGlossSize + i)] = std::clamp(sum / kTries, 0.05f, 1.f);
        }
    return table;
}

float glossAt(float cosine, float alpha) {
    const GlossTable& table = glossTable();
    const float x = std::clamp(cosine, 0.f, 1.f) * (kGlossSize - 1), y = std::clamp(alpha, 0.f, 1.f) * (kGlossSize - 1);
    const int i = std::min(int(x), kGlossSize - 2), j = std::min(int(y), kGlossSize - 2);
    const float a = x - float(i), b = y - float(j);
    const auto read = [&](int u, int v) { return table[size_t(v * kGlossSize + u)]; };
    return (read(i, j) * (1 - a) + read(i + 1, j) * a) * (1 - b) + (read(i, j + 1) * (1 - a) + read(i + 1, j + 1) * a) * b;
}
}  // namespace

const GlossTable& glossTable() {
    static const GlossTable table = makeGlossTable();
    return table;
}

// ---- Imágenes

namespace {

/// De 0 a 255 a cantidad de luz.
const std::array<float, 257>& linearTable() {
    static const std::array<float, 257> table = [] {
        std::array<float, 257> out{};
        for (size_t i = 0; i < 257; ++i) out[i] = std::pow(float(std::min<size_t>(i, 255)) / 255, 2.2f);
        return out;
    }();
    return table;
}

/// Lo mismo que linear(), sin calcular potencias.
Vec3 quickLinear(const Vec3& c) {
    const auto& table = linearTable();
    const auto one = [&](float v) {
        const float x = std::clamp(v, 0.f, 1.f) * 255;
        const auto i = size_t(x);
        return table[i] + (table[i + 1] - table[i]) * (x - float(i));
    };
    return {one(c.x()), one(c.y()), one(c.z())};
}

/// Logaritmo en base dos con un error de una centésima: de sobra para elegir un tamaño.
float quickLog2(float v) {
    const auto bits = std::bit_cast<uint32_t>(v);
    const float m = std::bit_cast<float>((bits & 0x7fffff) | 0x3f800000);
    return float(int(bits >> 23) - 127) + (m - 1) * (1.3465f - 0.3465f * m);
}

}  // namespace

SmallCopies::SmallCopies(std::shared_ptr<const Texture> image) : image_(std::move(image)) {
    detail_ = 0.5f * std::log2(float(image_->width()) * float(image_->height()));
    const Image& whole = image_->image();
    levels_.push_back({whole.width, whole.height, whole.rgba.data()});
    while (levels_.back().width > 1 || levels_.back().height > 1) {
        const Level from = levels_.back();
        const int w = std::max(from.width / 2, 1), h = std::max(from.height / 2, 1);
        std::vector<uint8_t> to(size_t(w) * size_t(h) * 4);
        tbb::parallel_for(tbb::blocked_range<int>(0, h, 32), [&](const tbb::blocked_range<int>& rows) {
            for (int y = rows.begin(); y < rows.end(); ++y)
                for (int x = 0; x < w; ++x) {
                    const int x0 = std::min(2 * x, from.width - 1), x1 = std::min(2 * x + 1, from.width - 1);
                    const int y0 = std::min(2 * y, from.height - 1), y1 = std::min(2 * y + 1, from.height - 1);
                    const uint8_t* p[4];
                    int n = 0, opaque = 0, sum[3] = {};
                    for (int v : {y0, y1})
                        for (int u : {x0, x1}) p[n++] = from.pixels + 4 * (size_t(v) * size_t(from.width) + size_t(u));
                    // Lo transparente no tiñe los bordes.
                    for (const uint8_t* q : p) opaque += q[3];
                    uint8_t* out = &to[4 * (size_t(y) * size_t(w) + size_t(x))];
                    for (const uint8_t* q : p)
                        for (int k = 0; k < 3; ++k) sum[k] += q[k] * (opaque ? q[3] : 1);
                    for (int k = 0; k < 3; ++k) out[k] = uint8_t((sum[k] + (opaque ? opaque : 4) / 2) / (opaque ? opaque : 4));
                    out[3] = uint8_t((opaque + 2) / 4);
                }
        });
        made_.push_back(std::move(to));
        levels_.push_back({w, h, made_.back().data()});
    }
}

template <class Fn>
auto SmallCopies::blend(const Vec2& uv, int level, const Fn& read) const {
    const Level& l = levels_[size_t(std::clamp(level, 0, int(levels_.size()) - 1))];
    const auto place = [](float c, int n, int& first, int& second) {
        c -= std::floor(c);
        if (!(c >= 0 && c < 1)) c = 0;
        const float x = c * float(n) - 0.5f;
        const int whole = x < 0 ? -1 : int(x);
        first = whole < 0 ? n - 1 : whole;
        second = first + 1 == n ? 0 : first + 1;
        return x - float(whole);
    };
    int x0, x1, y0, y1;
    const float a = place(uv.x(), l.width, x0, x1), b = place(1 - uv.y(), l.height, y0, y1);
    const auto at = [&](int x, int y) { return read(l.pixels + 4 * (size_t(y) * size_t(l.width) + size_t(x))); };
    using Value = decltype(read(l.pixels));
    return Value(Value(at(x0, y0) * (1 - a) + at(x1, y0) * a) * (1 - b) + Value(at(x0, y1) * (1 - a) + at(x1, y1) * a) * b);
}

Vec3 SmallCopies::raw(const Vec2& uv, int level) const {
    return blend(uv, level, [](const uint8_t* p) { return Vec3(float(p[0]), float(p[1]), float(p[2])); }) / 255;
}
Vec3 SmallCopies::sample(const Vec2& uv, int level) const { return quickLinear(raw(uv, level)); }
float SmallCopies::alpha(const Vec2& uv, int level) const {
    return blend(uv, level, [](const uint8_t* p) { return float(p[3]); }) / 255;
}

float Spread::operator()(uint32_t which) const {
    // Sucesiones de Roberts: cada dos o tres números cubren por igual un cuadrado o un cubo.
    static constexpr double kSteps[] = {0.8191725133961645, 0.6710436067037893, 0.5497004779019703,   // luz del cielo
                                        0.7548776662466927, 0.5698402909980532,                       // sol
                                        0.8191725133961645, 0.6710436067037893, 0.5497004779019703,   // lámpara
                                        0.8191725133961645, 0.6710436067037893, 0.5497004779019703};  // rebote
    // En enteros, la parte entera se pierde sola.
    uint64_t start = (starts_ ^ (uint64_t(which) + 1) * 0x9e3779b97f4a7c15ull) * 0xbf58476d1ce4e5b9ull;
    start = (start ^ (start >> 29)) * 0x94d049bb133111ebull;
    const auto step = uint64_t(kSteps[which % std::size(kSteps)] * 0x1.0p63) << 1;
    return float((start + step * (index_ + 1)) >> 40) * 0x1.0p-24f;
}

// ---- Preparación

void LightTracer::prepare(LightTracer* before) {
    const bool same = before && before->tris == tris;
    const auto tree = [&] {
        if (same) {
            mesh = std::move(before->mesh);
            mesh.move(positions, tris);
        } else mesh.build(positions, tris);
    };
    const auto looks = [&] {
        copies.resize(images.size());
        for (size_t i = 0; i < images.size(); ++i) {
            if (!images[i]) continue;
            if (before && i < before->copies.size() && before->images[i] == images[i]) copies[i] = before->copies[i];
            if (!copies[i]) copies[i] = std::make_shared<const SmallCopies>(images[i]);
        }
        kinds.resize(tris.size());
        std::vector<uint8_t> perFace(materials.size(), 0);
        for (size_t i = 0; i < materials.size(); ++i) {
            const Material& m = materials[i];
            if (m.texture && images[size_t(m.texture)]->hasAlpha()) perFace[i] |= kCutout, cutouts = true;
            if (m.glass > 0) perFace[i] |= kGlass;
            if (m.skin > 0) perFace[i] |= kSkin;
        }
        for (size_t i = 0; i < tris.size(); ++i) kinds[i] = perFace[size_t(triMaterial[i])];
        if (!map) return;
        uvs.resize(tris.size());
        detail.resize(tris.size());
        tbb::parallel_for(tbb::blocked_range<size_t>(0, tris.size(), 2048), [&](const tbb::blocked_range<size_t>& range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                const Vec3 rests[3] = {map->rest(tris[i][0]), map->rest(tris[i][1]), map->rest(tris[i][2])};
                map->piece(size_t(triMaterial[i]), rests, uvs[i].data());
                const Vec3 &a = positions[size_t(tris[i][0])], e1 = positions[size_t(tris[i][1])] - a, e2 = positions[size_t(tris[i][2])] - a;
                const Vec2 d1 = uvs[i][1] - uvs[i][0], d2 = uvs[i][2] - uvs[i][0];
                const float image = std::abs(d1.x() * d2.y() - d1.y() * d2.x()), area = e1.cross(e2).norm();
                detail[i] = area > 0 && image > 0 ? 0.5f * std::log2(image / area) : -100.f;
            }
        });
    };
    const auto light = [&] {
        for (Smoke& s : smokes) s.prepareCpu();
        glossTable();
        if (!environment) return;
        const bool equal = before && before->photo && before->environment == environment && before->scene.environmentTurn == scene.environmentTurn && before->scene.sky == scene.sky;
        photo = equal ? before->photo : std::make_shared<const SkyPhoto>(environment, scene.environmentTurn, scene.sky);
    };
    tbb::parallel_invoke(tree, looks, light);
}

Ray LightTracer::straightRay(float px, float py) const {
    const float sx = (2 * px - float(width)) / float(height), sy = 1 - 2 * py / float(height);
    return {eye, (forward + (right * sx + up * sy) * scaleY).normalized()};
}

Ray LightTracer::cameraRay(float px, float py, Dice& dice) const {
    const float sx = (2 * px - float(width)) / float(height), sy = 1 - 2 * py / float(height);
    Vec3 d = forward + (right * sx + up * sy) * scaleY, origin = eye;
    if (scene.aperture > 0) {
        const float r = scene.aperture * std::sqrt(dice()), t = 2 * kPiF * dice();
        const Vec3 lens = right * (r * std::cos(t)) + up * (r * std::sin(t));
        d = d * focus - lens;
        origin += lens;
    }
    return {origin, d.normalized()};
}

// ---- Aspecto de cada lugar

Vec2 LightTracer::imageAt(size_t i, float u, float v) const {
    // Donde la imagen da la vuelta a una esfera o un cilindro, la coordenada no avanza en línea recta.
    if (map->turnLength(size_t(triMaterial[i])) != 0)
        return map->at(size_t(triMaterial[i]), map->rest(tris[i][0]) * (1 - u - v) + map->rest(tris[i][1]) * u + map->rest(tris[i][2]) * v);
    return uvs[i][0] * (1 - u - v) + uvs[i][1] * u + uvs[i][2] * v;
}

/// Cuánto cambia la coordenada de la imagen al avanzar por cada lado de un triángulo.
std::pair<Vec2, Vec2> LightTracer::imageChange(size_t i, float u, float v) const {
    const float turn = map->turnLength(size_t(triMaterial[i]));
    if (turn == 0) return {uvs[i][1] - uvs[i][0], uvs[i][2] - uvs[i][0]};
    const Vec2 at = imageAt(i, u, v);
    constexpr float kStep = 1.f / 256;
    const auto change = [&](float du, float dv) {
        Vec2 d = imageAt(i, u + du, v + dv) - at;
        d.x() -= std::round(d.x() / turn) * turn;
        return Vec2(d / kStep);
    };
    return {change(kStep, 0), change(0, kStep)};
}

/// Copia de la imagen cuyos píxeles se parecen a los de la pantalla. `footprint`: metros que abarca el rayo.
int LightTracer::levelOf(size_t i, int32_t image, float footprint) const {
    if (!(footprint > 0)) return 0;
    const float wanted = detail[i] + copies[size_t(image)]->detail() + quickLog2(footprint);
    return int(std::clamp(wanted + 0.3f, 0.f, 16.f));
}

float LightTracer::opacity(size_t i, float u, float v, float footprint) const {
    const int32_t image = materials[size_t(triMaterial[i])].texture;
    const float a = copies[size_t(image)]->alpha(imageAt(i, u, v), levelOf(i, image, footprint));
    return std::clamp(a * 1.5f - 0.2f, 0.f, 1.f);  // bordes algo más firmes: menos grano
}

/// Material de un triángulo con el color y la rugosidad de sus imágenes, y la pintura encima.
Material LightTracer::painted(size_t i, float u, float v, float footprint, bool whole) const {
    Material m = materials[size_t(triMaterial[i])];
    if (m.texture || m.roughTexture) {
        const Vec2 at = imageAt(i, u, v);
        if (m.texture) m.color = m.color.cwiseProduct(copies[size_t(m.texture)]->sample(at, levelOf(i, m.texture, footprint)));
        // El verde es la claridad en una imagen gris, y la rugosidad en las de GLTF.
        if (m.roughTexture && whole) m.roughness *= copies[size_t(m.roughTexture)]->raw(at, levelOf(i, m.roughTexture, footprint)).y();
    }
    if (!paint.empty()) {
        const Vec4 p = paint[size_t(tris[i][0])] * (1 - u - v) + paint[size_t(tris[i][1])] * u + paint[size_t(tris[i][2])] * v;
        const float amount = p.w();
        if (amount > 1e-6f) m.color = mix(m.color, linear((p.head<3>() / amount).cwiseMin(1.f)), std::min(amount, 1.f));
    }
    return m;
}

/// Normal cambiada por el mapa de normales.
Vec3 LightTracer::detailed(const Hit& hit, float footprint) const {
    const auto i = size_t(hit.triangle);
    const Material& m = materials[size_t(triMaterial[i])];
    const Vec3 a = positions[size_t(tris[i][0])], e1 = positions[size_t(tris[i][1])] - a, e2 = positions[size_t(tris[i][2])] - a;
    const auto [d1, d2] = imageChange(i, hit.u, hit.v);
    // Direcciones de la superficie en las que crecen las dos coordenadas de la imagen.
    const float turned = d1.x() * d2.y() - d1.y() * d2.x() < 0 ? -1.f : 1.f;
    const Vec3& n = hit.normal;
    Vec3 sideways = (e1 * d2.y() - e2 * d1.y()) * turned, upward = (e2 * d1.x() - e1 * d2.x()) * turned;
    sideways = (sideways - n * n.dot(sideways)).normalized();
    upward = (upward - n * n.dot(upward)).normalized();
    const Vec3 c = copies[size_t(m.normalTexture)]->raw(imageAt(i, hit.u, hit.v), levelOf(i, m.normalTexture, footprint)) * (255 / 127.5f) - Vec3::Constant(128 / 127.5f);
    const Vec3 bent = (sideways * c.x() * m.normalAmount + upward * c.y() * m.normalAmount + n * std::max(c.z(), 0.01f)).normalized();
    return bent.allFinite() && bent.dot(hit.face) > 0.05f ? bent : hit.normal;
}

/// Hacia dónde van las hebras: de abajo arriba en la imagen.
Vec3 LightTracer::strand(const Hit& hit) const {
    const auto i = size_t(hit.triangle);
    const Vec3 a = positions[size_t(tris[i][0])], e1 = positions[size_t(tris[i][1])] - a, e2 = positions[size_t(tris[i][2])] - a;
    if (!map) return Vec3::Zero();
    const auto [d1, d2] = imageChange(i, hit.u, hit.v);
    const float turned = d1.x() * d2.y() - d1.y() * d2.x() < 0 ? -1.f : 1.f;
    const Vec3 upward = (e2 * d1.x() - e1 * d2.x()) * turned, flat = (upward - hit.normal * hit.normal.dot(upward)).normalized();
    return flat.allFinite() ? flat : Vec3(Vec3::Zero());
}

/// Normal inclinada por la imagen de relieve.
Vec3 LightTracer::embossed(const Hit& hit) const {
    const auto i = size_t(hit.triangle);
    const Material& m = materials[size_t(triMaterial[i])];
    const Texture& image = *images[size_t(m.bumpTexture)];
    const Vec3 &a = positions[size_t(tris[i][0])], e1 = positions[size_t(tris[i][1])] - a, e2 = positions[size_t(tris[i][2])] - a;
    const Vec2 at = imageAt(i, hit.u, hit.v);
    const auto [d1, d2] = imageChange(i, hit.u, hit.v);
    const float du = 0.5f / float(image.width()), dv = 0.5f / float(image.height());
    const float hu = (image.level(at + Vec2(du, 0)) - image.level(at - Vec2(du, 0))) / (2 * du);
    const float hv = (image.level(at + Vec2(0, dv)) - image.level(at - Vec2(0, dv))) / (2 * dv);
    // Altura que se gana por cada lado, y con ella la cuesta sobre la superficie.
    const float h1 = (hu * d1.x() + hv * d1.y()) * m.bump, h2 = (hu * d2.x() + hv * d2.y()) * m.bump;
    const Vec3 n = e1.cross(e2);
    const float area = n.squaredNorm();
    if (!(area > 0)) return hit.normal;
    const Vec3 slope = (e2.cross(n) * h1 + n.cross(e1) * h2) / area;
    const Vec3 bent = (hit.normal - slope).normalized();
    return bent.allFinite() && bent.dot(hit.face) > 0.05f ? bent : hit.normal;
}

Vec3 LightTracer::skyLight(const Vec3& d) const {
    return d.y() < 0 ? Vec3(horizon * 0.6f) : mix(horizon, zenith, std::sqrt(d.y()));
}

// ---- Rayos

namespace {

/// Número de 0 a 1 que solo depende del triángulo y del rayo, no del orden en que se encuentra.
float cutAt(int32_t triangle, float pick) {
    return Dice(uint32_t(triangle), uint64_t(pick * 0x1.0p24f))();
}

}  // namespace

Hit LightTracer::closest(const Ray& ray, float pick, float pixel) const {
    Hit hit;
    hit.t = ray.maxT;
    mesh.visit<true>(ray, ray.maxT, [&](int32_t id, float t, float u, float v) {
        if (cutouts && kinds[size_t(id)] & kCutout && opacity(size_t(id), u, v, t * pixel) <= cutAt(id, pick)) return Meet::Pass;
        hit.t = t, hit.triangle = id, hit.u = u, hit.v = v;
        return Meet::Keep;
    });
    if (hit.triangle >= 0) {
        const auto i = size_t(hit.triangle);
        const Vec3 &a = positions[size_t(tris[i][0])], &b = positions[size_t(tris[i][1])], &c = positions[size_t(tris[i][2])];
        hit.face = (b - a).cross(c - a).normalized();
        hit.normal = (corners[3 * i] * (1 - hit.u - hit.v) + corners[3 * i + 1] * hit.u + corners[3 * i + 2] * hit.v).normalized();
        if (!(hit.normal.dot(hit.face) > 0)) hit.normal = hit.face;
        hit.material = &materials[size_t(triMaterial[i])];
        hit.lightPdf = lampPdf[i];
    }
    ballTree.visit(ray, hit.t, [&](int32_t first, int32_t last, float& limit) {
        for (int32_t i = first; i < last; ++i) {
            const Ball& ball = balls[size_t(i)];
            const Vec3 to = ball.center - ray.origin;
            const float along = to.dot(ray.direction), side = (to - ray.direction * along).squaredNorm();
            const float inner = ball.radius * ball.radius - side;
            if (inner < 0) continue;
            const float root = std::sqrt(inner);
            const float t = along - root > epsilon ? along - root : along + root;
            if (!(t > epsilon && t < limit)) continue;
            limit = t;
            hit.face = hit.normal = (ray.origin + ray.direction * t - ball.center) / ball.radius;
            hit.material = &ball.material;
            hit.triangle = -1;
            hit.lightPdf = 0;
        }
        return false;
    });
    if (scene.ground && ray.direction.y() != 0) {
        const float t = (groundHeight - ray.origin.y()) / ray.direction.y();
        if (t > epsilon && t < hit.t) {
            hit.t = t;
            hit.face = hit.normal = Vec3::UnitY();
            hit.material = &groundMaterial;
            hit.triangle = -1;
            hit.lightPdf = 0;
        }
    }
    return hit;
}

/// Parte de la luz que llega desde `maxT` hasta el origen del rayo. El vidrio
/// y el humo dejan pasar una parte.
Vec3 LightTracer::passes(Ray ray, Dice& dice, float pixel) const {
    float thickness = 0;
    for (const Smoke& s : smokes)
        if (s.march(ray, 20, dice(), thickness, nullptr) >= 0) return Vec3::Zero();
    if (scene.ground && ray.direction.y() != 0) {
        const float t = (groundHeight - ray.origin.y()) / ray.direction.y();
        if (t > epsilon && t < ray.maxT) return Vec3::Zero();
    }
    Vec3 through = Vec3::Ones();
    bool blocked = false;
    const auto tinted = [&](const Vec3& color, float glass, float c) {
        through = through.cwiseProduct(color) * (glass * (1 - (0.03f + 0.97f * fifth(1 - std::min(c, 1.f)))));
        return blocked = luminance(through) < 1e-3f;
    };
    ballTree.visit(ray, ray.maxT, [&](int32_t first, int32_t last, float& limit) {
        for (int32_t i = first; i < last; ++i) {
            const Ball& ball = balls[size_t(i)];
            const Vec3 to = ball.center - ray.origin;
            const float along = to.dot(ray.direction), inner = ball.radius * ball.radius - (to - ray.direction * along).squaredNorm();
            if (inner < 0) continue;
            const float root = std::sqrt(inner);
            for (const float t : {along - root, along + root}) {
                if (!(t > epsilon && t < limit)) continue;
                if (ball.material.glass <= 0) return blocked = true;
                if (tinted(ball.material.color, ball.material.glass, root / ball.radius)) return true;
            }
        }
        return false;
    });
    if (blocked) return Vec3::Zero();
    const float pick = cutouts ? dice() : 0;
    mesh.visit<false>(ray, ray.maxT, [&](int32_t id, float t, float u, float v) {
        const auto i = size_t(id);
        const uint8_t kind = kinds[i];
        if ((kind & (kCutout | kGlass)) == 0) {
            blocked = true;
            return Meet::Stop;
        }
        if (kind & kCutout && opacity(i, u, v, t * pixel) <= cutAt(id, pick)) return Meet::Pass;
        if (!(kind & kGlass)) {
            blocked = true;
            return Meet::Stop;
        }
        const Vec3 n = corners[3 * i] * (1 - u - v) + corners[3 * i + 1] * u + corners[3 * i + 2] * v;
        const Material& m = materials[size_t(triMaterial[i])];
        return tinted(m.usesImages() || !paint.empty() ? painted(i, u, v, t * pixel, false).color : m.color, m.glass, std::abs(n.normalized().dot(ray.direction))) ? Meet::Stop : Meet::Pass;
    });
    return blocked ? Vec3(Vec3::Zero()) : Vec3(through * std::exp(-thickness));
}

/// Luz directa del cielo fotografiado, del sol y de las lámparas que sale hacia quien mira.
/// `reflects(dirección, pdf)` dice qué parte de la que llega de ahí lo hace, y
/// `number(n)` da el número al azar n de los que se reparten entre muestras.
template <class Reflects, class Number>
Vec3 LightTracer::directLight(const Vec3& p, const Reflects& reflects, Dice& dice, const Number& number, float pixel) const {
    Vec3 light = Vec3::Zero();
    float pdf;
    if (photo) {
        const float pick = number(0), a = number(1), b = number(2);
        Vec3 sky;
        float chance;
        const Vec3 d = photo->choose(pick, a, b, sky, chance), f = reflects(d, pdf);
        if (luminance(f) > 0) light += f.cwiseProduct(sky).cwiseProduct(passes({p, d}, dice, pixel)) * (power(chance, pdf) / chance);
    }
    if (scene.sun > 0) {
        // Uno tras otro: el orden en que se calculan los argumentos cambia con el compilador.
        const float b = number(3), a = number(4);
        const Vec3 d = Frame(sunDirection).toWorld(inCone(a, b, sunCosine));
        const Vec3 f = reflects(d, pdf);
        if (luminance(f) > 0) light += f.cwiseProduct(sunLight).cwiseProduct(passes({p, d}, dice, pixel)) * kPiF;
    }
    if (!lamps.empty()) {
        const float pick = number(5) * lampSums.back();
        const auto n = std::min(size_t(std::upper_bound(lampSums.begin(), lampSums.end(), pick) - lampSums.begin()), lamps.size() - 1);
        const auto i = size_t(lamps[n]);
        const float r = std::sqrt(number(6)), s = number(7);
        const Vec3 &a = positions[size_t(tris[i][0])], &b = positions[size_t(tris[i][1])], &c = positions[size_t(tris[i][2])];
        const Vec3 q = a * (1 - r) + b * (r * (1 - s)) + c * (r * s), to = q - p;
        const float distance = to.norm();
        if (distance > epsilon * 10) {
            const Vec3 d = to / distance;
            const float cosine = std::abs((b - a).cross(c - a).normalized().dot(d));
            const Vec3 f = reflects(d, pdf);
            if (cosine > 1e-4f && luminance(f) > 0) {
                const float lamp = lampPdf[i] * distance * distance / cosine;
                const Material& m = materials[size_t(triMaterial[i])];
                const Vec3 color = m.usesImages() || !paint.empty() ? painted(i, r * (1 - s), r * s, 0, false).color : m.color;
                light += f.cwiseProduct(color).cwiseProduct(passes({p, d, distance * 0.999f - epsilon * 4}, dice, pixel)) *
                         (m.emission * power(lamp, pdf) / lamp);
            }
        }
    }
    return light;
}

// ---- Piel

namespace {

/// Cuánta luz sale a distancia `r` de donde entró (Christensen y Burley, 2015), por metro cuadrado.
float spreadAt(float r, float d) { return (std::exp(-r / d) + std::exp(-r / (3 * d))) / (8 * kPiF * d * std::max(r, 1e-7f)); }

constexpr float kSkinReach[3] = {0.00367f, 0.00137f, 0.00068f};  ///< Metros que recorren el rojo, el verde y el azul dentro de la piel.
constexpr float kSkinShine = 0.028f;

}  // namespace

bool LightTracer::throughSkin(const Vec3& p, const Vec3& n, const Material& m, Dice& dice, Vec3& out, Vec3& outNormal, Vec3& weight) const {
    float d[3];
    for (int k = 0; k < 3; ++k) {
        const float a = std::clamp(m.color[k], 0.f, 1.f) - 0.33f;
        d[k] = kSkinReach[k] * m.skin / (3.5f + 100 * a * a * a * a);
    }
    // Se busca alrededor, casi siempre mirando de frente a la superficie y a veces de lado, para dar la vuelta a la nariz.
    const Frame frame(n);
    const Vec3 axes[3] = {frame.z, frame.x, frame.y};
    constexpr float kOften[3] = {0.5f, 0.25f, 0.25f};
    const float which = dice();
    const int axis = which < kOften[0] ? 0 : which < kOften[0] + kOften[1] ? 1 : 2;
    const int channel = std::min(int(dice() * 3), 2);
    const float farther = dice() < 0.25f ? 1.f : 3.f, r = -std::log(1 - dice() * 0.998f) * d[channel] * farther, turn = 2 * kPiF * dice();
    const float longest = 3 * d[0] * 6.3f;
    if (r >= longest) return false;
    const Vec3 &along = axes[axis], &x = axes[(axis + 1) % 3], &y = axes[(axis + 2) % 3];
    const float reach = std::sqrt(longest * longest - r * r);
    const Ray ray{p + x * (r * std::cos(turn)) + y * (r * std::sin(turn)) + along * reach, -along, 2 * reach};
    // Entre todas las superficies de piel que se cruzan se elige una, más a menudo las cercanas.
    int32_t chosen = -1;
    float total = 0, share = 0, best = -std::numeric_limits<float>::infinity(), u = 0, v = 0;
    const float pick = dice();
    mesh.visit<false>(ray, ray.maxT, [&](int32_t id, float t, float hu, float hv) {
        if (!(kinds[size_t(id)] & kSkin)) return Meet::Pass;
        const float w = spreadAt(std::sqrt(r * r + (t - reach) * (t - reach)), d[0]) + 1e-6f;
        total += w;
        // El orden en que aparecen no cambia quién gana (Efraimidis y Spirakis, 2006).
        if (const float key = std::log(cutAt(id, pick) + 1e-9f) / w; key > best) best = key, share = w, chosen = id, u = hu, v = hv;
        return Meet::Pass;
    });
    if (chosen < 0) return false;
    const auto i = size_t(chosen);
    const Vec3 &a = positions[size_t(tris[i][0])], e1 = positions[size_t(tris[i][1])] - a, e2 = positions[size_t(tris[i][2])] - a;
    const Vec3 face = e1.cross(e2).normalized();
    outNormal = (corners[3 * i] * (1 - u - v) + corners[3 * i + 1] * u + corners[3 * i + 2] * v).normalized();
    if (!(outNormal.dot(face) > 0)) outNormal = face;
    const Vec3 q = a + e1 * u + e2 * v, offset = q - p;
    out = q + face * epsilon;
    float chance = 0;
    for (int k = 0; k < 3; ++k) {
        const float facing = std::abs(face.dot(axes[k]));
        const float flat = (offset - axes[k] * offset.dot(axes[k])).norm();
        for (const float dk : d) chance += kOften[k] * facing / 3 * spreadAt(flat, dk) / 0.998f;
    }
    if (!(chance > 0)) return false;
    const float distance = offset.norm();
    for (int k = 0; k < 3; ++k) weight[k] = spreadAt(distance, d[k]) * (total / share) / chance;
    // Lejos de lo que se ha podido sortear, un solo recorrido no debe pesar por muchos.
    weight = weight.cwiseMin(6.f);
    return true;
}

// ---- El recorrido de la luz

Vec3 LightTracer::trace(Ray ray, Dice& dice, PixelSample& seen, const TraceOptions& options, FirstSeen* first) const {
    Vec3 light = Vec3::Zero(), carried = Vec3::Ones();
    bool clear = true;    ///< Desde la cámara solo se ha pasado por vidrio.
    bool counted = false; ///< Las lámparas ya se han sumado aparte, con probabilidad `pdf`.
    float pdf = 0;
    float walked = 0, pixel = options.pixel;
    const auto add = [&](const Vec3& l, int bounce) {
        Vec3 c = carried.cwiseProduct(l);
        // Limita los puntos sueltos muy brillantes de la luz indirecta.
        if (const float m = c.maxCoeff(); bounce > 0 && m > options.limit) c *= options.limit / m;
        light += c;
    };
    // Lugares por los que se pasa, para apuntar en la memoria la luz que ha salido de cada uno.
    struct Stop {
        Vec3 p, normal, carried, light;
    };
    std::array<Stop, 12> stops;
    size_t stopped = 0;
    const auto remember = [&] {
        for (size_t i = 0; i < stopped; ++i) {
            const Stop& s = stops[i];
            if (!(s.carried.minCoeff() > 1e-4f)) continue;
            const Vec3 out = (light - s.light).cwiseQuotient(s.carried);
            options.cache->add(s.p, s.normal, out);
        }
    };
    const int bounces = std::min(options.bounces, int(stops.size()));
    for (int bounce = 0; bounce < bounces; ++bounce) {
        const float pick = !cutouts ? 0 : bounce == 0 && options.cut >= 0 ? options.cut : dice();
        const auto number = [&](uint32_t which) { return bounce == 0 && options.spread ? (*options.spread)(which) : dice(); };
        Hit hit = closest(ray, pick, pixel);
        walked += hit.material ? hit.t : 0;
        const float footprint = walked * pixel;
        Material skinned;
        if (hit.triangle >= 0 && (hit.material->usesImages() || !paint.empty())) {
            skinned = painted(size_t(hit.triangle), hit.u, hit.v, footprint, clear || !options.cache);
            if (skinned.bumpTexture && (bounce == 0 || !options.cache)) hit.normal = embossed(hit);
            if (skinned.normalTexture && (bounce == 0 || !options.cache)) hit.normal = detailed(hit, footprint);
            hit.material = &skinned;
        }
        bool matte = false;
        if (photo && hit.material == &groundMaterial) {
            // El suelo tiene el color de la fotografía: donde nada lo tapa, no se distingue de ella.
            skinned = groundMaterial;
            const Vec3 behind = clear ? photo->sharp(ray.direction) : photo->light(ray.direction);
            skinned.color = behind.cwiseQuotient(photo->onGround().cwiseMax(1e-6f)).cwiseMin(clear ? 6.f : 0.8f);
            hit.material = &skinned;
            matte = true;
        }
        if (bounce == 0 && hit.material) {
            // Se anota lo primero que se ve, sin azar, aunque haya humo delante.
            if (hit.material->glass <= 0) seen.albedo = hit.material->color.cwiseMax(0.02f).cwiseMin(1.f);
            seen.normal = hit.normal;
            seen.depth = hit.t;
            if (first) {
                first->found = true;
                first->triangle = hit.triangle;
                first->ball = hit.triangle < 0 && !balls.empty() && hit.material >= &balls.front().material && hit.material <= &balls.back().material
                                  ? int32_t((reinterpret_cast<const char*>(hit.material) - reinterpret_cast<const char*>(&balls.front().material)) / std::ptrdiff_t(sizeof(Ball))) : -1;
                first->u = hit.u;
                first->v = hit.v;
                first->point = ray.origin + ray.direction * hit.t;
            }
        }
        if (options.only) {
            if (!hit.material) return photo ? photo->sharp(ray.direction) : skyLight(ray.direction);
            seen.alpha = 1;
            return hit.material->color * hit.material->emission;
        }
        Ray segment = ray;
        segment.maxT = hit.t;
        const Smoke* scatter = nullptr;
        for (const Smoke& s : smokes) {
            Vec3 flames = Vec3::Zero();
            float thickness = 0;
            const float jitter = dice(), limit = -std::log(1 - dice());
            const float t = s.march(segment, limit, jitter, thickness, &flames);
            add(flames, bounce);
            // Las llamas tapan tanto como brillan.
            if (bounce == 0) seen.alpha = std::max(seen.alpha, std::min(flames.maxCoeff() * brightness, 1.f));
            if (t < 0) continue;
            segment.maxT = t;
            scatter = &s;
        }
        if (bounce == 0 && (scatter || hit.material)) seen.alpha = 1;
        if (scatter) {
            const Vec3 p = ray.origin + ray.direction * segment.maxT, from = ray.direction;
            carried = carried.cwiseProduct(scatter->color);
            const auto phase = [&](const Vec3& d, float& density) {
                const float k = 1 + kForward * kForward - 2 * kForward * from.dot(d);
                density = (1 - kForward * kForward) / (4 * kPiF * k * std::sqrt(k));
                return Vec3(Vec3::Constant(density));
            };
            add(directLight(p, phase, dice, number, pixel), bounce);
            const float k = (1 - kForward * kForward) / (1 - kForward + 2 * kForward * dice());
            const float c = std::clamp((1 + kForward * kForward - k * k) / (2 * kForward), -1.f, 1.f);
            const float s = std::sqrt(1 - c * c), t = 2 * kPiF * dice();
            ray = {p, Frame(from).toWorld(Vec3(s * std::cos(t), s * std::sin(t), c))};
            phase(ray.direction, pdf);
            clear = false;
            counted = true;
        } else {
            if (!hit.material) {
                if (transparent && bounce == 0) break;
                if (photo) {
                    if (clear || !counted) add(photo->sharp(ray.direction), bounce);
                    else {
                        const float chance = photo->pdf(ray.direction);
                        // En un espejo se mira la fotografía entera; en lo demás, la misma copia que al buscar la luz a propósito.
                        if (pdf > 200 * chance) add(photo->sharp(ray.direction), bounce);
                        else add(photo->light(ray.direction) * power(pdf, chance), bounce);
                    }
                    break;
                }
                add(skyLight(ray.direction), bounce);
                if (clear && scene.sun > 0 && ray.direction.dot(sunDirection) > sunCosine)
                    add(sunLight / (2 * (1 - sunCosine)), bounce);
                break;
            }
            const Material& m = *hit.material;
            const Vec3 p = ray.origin + ray.direction * hit.t;
            if (m.emission > 0) {
                const float lamp = hit.lightPdf * hit.t * hit.t / std::max(std::abs(hit.face.dot(ray.direction)), 1e-6f);
                add(m.color * (m.emission * (counted && hit.lightPdf > 0 ? power(pdf, lamp) : 1.f)), bounce);
            }
            if (bounce == 0 && &m == &groundMaterial) {
                // El suelo se funde con el horizonte a lo lejos.
                const float haze = 1 - std::exp(-std::max(hit.t - 4 * reach, 0.f) / (25 * reach));
                add(horizon * haze, bounce);
                carried *= 1 - haze;
            }
            const bool leaving = hit.face.dot(ray.direction) > 0;
            const float sign = leaving ? -1.f : 1.f;
            Vec3 n = hit.normal * sign;
            const Vec3 face = hit.face * sign;
            if (!(n.dot(ray.direction) < -1e-4f)) n = face;
            if (m.glass > 0 && dice() < m.glass) {
                const float ratio = leaving ? kIor : 1 / kIor, c = std::min(-n.dot(ray.direction), 1.f);
                const float k = 1 - ratio * ratio * (1 - c * c);
                float reflect = 1;
                if (k > 0) {
                    const float q = std::sqrt(k), i = leaving ? kIor : 1.f, o = leaving ? 1.f : kIor;
                    const float a = (i * c - o * q) / (i * c + o * q), b = (i * q - o * c) / (i * q + o * c);
                    reflect = (a * a + b * b) / 2;
                }
                Vec3 d;
                float side = 1;
                if (dice() < reflect) {
                    d = ray.direction + n * (2 * c);
                    if (d.dot(face) < 0) d = ray.direction - face * (2 * ray.direction.dot(face));
                } else {
                    d = ray.direction * ratio + n * (ratio * c - std::sqrt(k));
                    carried = carried.cwiseProduct(m.color);
                    side = -1;
                }
                ray = {p + face * (epsilon * side), d.normalized()};
                counted = false;
            } else if (m.skin > 0 && clear && hit.triangle >= 0 && !leaving) {
                // La piel tiene dos brillos, uno fino de la grasa y otro más ancho, y una luz que entra y sale por otro lado.
                const Frame frame(n);
                const Vec3 out = frame.toLocal(-ray.direction);
                const float rough = std::clamp(m.roughness, 0.15f, 1.f) * (dice() < 0.4f ? 0.6f : 1.f);
                const Surface shine(Vec3::Zero(), Vec3::Constant(kSkinShine), rough * rough, out.z());
                const float mirrored = shine.fresnel(out.z()).x(), often = std::clamp(mirrored * 2.5f, 0.12f, 0.6f);
                const Vec3 origin = p + face * epsilon;
                add(directLight(origin, [&](const Vec3& d, float& density) {
                    density = 0;
                    const Vec3 f = d.dot(face) > 0 ? shine.evaluate(out, frame.toLocal(d), density) : Vec3(Vec3::Zero());
                    density *= often;
                    return f;
                }, dice, number, pixel), bounce);
                Vec3 exit = origin, exitNormal = n, weight = Vec3::Ones();
                const bool comes = throughSkin(p, n, m, dice, exit, exitNormal, weight);
                const Vec3 color = m.color.cwiseProduct(weight) * (1 - mirrored);
                if (comes)
                    add(directLight(exit, [&](const Vec3& d, float& density) {
                        const float c = std::max(d.dot(exitNormal), 0.f);
                        density = (1 - often) * c / kPiF;
                        return Vec3(color * (c / kPiF));
                    }, dice, [&](uint32_t) { return dice(); }, pixel), bounce);
                const float a = number(8), b = number(9);
                if (dice() < often) {
                    const Vec3 d = shine.choose(out, a, b, 0), f = shine.evaluate(out, d, pdf);
                    if (!(pdf > 0)) break;
                    carried = carried.cwiseProduct(f / pdf) / often;
                    pdf *= often;
                    ray = {origin, frame.toWorld(d).normalized()};
                    if (ray.direction.dot(face) <= 0) break;
                } else {
                    if (!comes) break;
                    const Vec3 d = Frame(exitNormal).toWorld(Vec3(std::sqrt(a) * std::cos(2 * kPiF * b), std::sqrt(a) * std::sin(2 * kPiF * b), std::sqrt(std::max(1 - a, 1e-6f))));
                    carried = carried.cwiseProduct(color) / (1 - often);
                    pdf = (1 - often) * std::max(d.dot(exitNormal), 1e-4f) / kPiF;
                    ray = {exit, d.normalized()};
                }
                clear = false;
                counted = true;
            } else {
                Material look = m;
                bool fur = false;
                if (m.hair > 0 && hit.triangle >= 0) {
                    // Cada hebra es un cilindro: su normal da la vuelta alrededor de ella.
                    if (const Vec3 along = strand(hit); along.squaredNorm() > 0) {
                        const float s = (2 * dice() - 1) * std::min(m.hair, 1.f) * 0.95f;
                        n = (n * std::sqrt(1 - s * s) + n.cross(along) * s).normalized();
                        if (!(n.dot(ray.direction) < -1e-4f)) n = (n - ray.direction * (n.dot(ray.direction) + 1e-3f)).normalized();
                        fur = true;
                    }
                }
                // Tras un rebote difuso, un brillo fino solo añade puntos sueltos.
                if (options.cache && !clear) look.roughness = std::max(look.roughness, 0.45f);
                const Frame frame(n);
                const Vec3 out = frame.toLocal(-ray.direction);
                Surface surface = matte ? Surface(look.color, Vec3::Zero(), 1, out.z()) : Surface(look, look.color, out.z());
                if (matte) surface.specular = surface.edge = 0;
                else surface.boost += surface.f0 * (1 / glossAt(out.z(), surface.alpha) - 1);
                const Vec3 origin = p + face * epsilon;
                if (options.cache && surface.diffuse.maxCoeff() > 0 && look.metal < 0.5f) {
                    const Vec3 whole = (surface.diffuse + surface.f0 * 0.7f).cwiseMax(0.01f);
                    // En los rincones, lo que se recuerda es demasiado gordo: se sigue el recorrido.
                    if (bounce > 0 && !clear && dice() > 0.06f) {
                        const float size = options.cache->sizeAt(p);
                        if (hit.t > 1.5f * size) {
                            const float a = (dice() - 0.5f) * size, b = (dice() - 0.5f) * size;
                            const Frame flat(hit.face * sign);
                            Vec3 known;
                            if (options.cache->find(p + flat.x * a + flat.y * b, face, known)) {
                                add(known.cwiseProduct(whole), bounce);
                                break;
                            }
                        }
                    }
                    if (stopped < stops.size() && (bounce > 0 || look.roughness > 0.3f)) stops[stopped++] = {p, face, carried.cwiseProduct(whole), light};
                }
                const auto reflects = [&](const Vec3& d, float& density) {
                    density = 0;
                    return fur || d.dot(face) > 0 ? surface.evaluate(out, frame.toLocal(d), density) : Vec3(Vec3::Zero());
                };
                // A una hebra le llega luz por los dos lados de la cinta en la que está dibujada.
                const auto from = [&](const Vec3& d) { return fur && d.dot(face) < 0 ? Vec3(p - face * epsilon) : origin; };
                if (!fur) add(directLight(origin, reflects, dice, number, pixel), bounce);
                else {
                    const Vec3 middle = p - ray.direction * (epsilon * 2);
                    add(directLight(middle, [&](const Vec3& d, float& density) {
                        // Desde este lado de la cinta; por el otro la tapa ella misma.
                        density = 0;
                        return surface.evaluate(out, frame.toLocal(d), density);
                    }, dice, number, pixel), bounce);
                }
                const float a = number(8), b = number(9), c = number(10);
                const Vec3 d = frame.toWorld(surface.choose(out, a, b, c)).normalized();
                const Vec3 f = reflects(d, pdf);
                if (!(pdf > 0)) break;
                carried = carried.cwiseProduct(f / pdf);
                ray = {from(d), d};
                clear = false;
                counted = true;
            }
            // Cada rebote abre el haz: lo que se ve después no necesita detalle.
            if (!clear && options.pixel > 0) pixel = std::max(pixel, 0.03f);
        }
        if (bounce >= 2) {
            const float survive = std::clamp(carried.maxCoeff(), 0.05f, 0.95f);
            if (dice() >= survive) break;
            carried /= survive;
        }
    }
    if (options.cache) remember();
    return light;
}

}  // namespace ff
