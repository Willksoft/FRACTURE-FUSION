#include "ff/render/path_tracer.h"

#include "ff/ai.h"

#include "gpu_tracer.h"
#include "tracer_scene.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

namespace ff {
namespace {

constexpr int kBounces = 10;
constexpr float kIor = 1.4f;
constexpr float kForward = 0.35f;  ///< Cuánto sigue la luz de frente al chocar con el humo.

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

    Surface(const Material& m, const Vec3& color, float cosine)
        : diffuse(color * (1 - m.metal)), f0(mix(Vec3::Constant(0.04f), color, m.metal)),
          alpha(std::max(m.roughness * m.roughness, 0.004f)) {
        const float s = luminance(fresnel(cosine)), d = luminance(diffuse);
        specular = std::clamp(s / std::max(s + d, 1e-6f), 0.1f, 1.f);
        if (d <= 0) specular = 1;
    }
    Vec3 fresnel(float c) const {
        const float k = std::pow(std::clamp(1 - c, 0.f, 1.f), 5.f);
        return f0 + (Vec3::Ones() - f0) * k;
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
    Vec3 choose(const Vec3& out, Dice& dice) const {
        const float a = dice(), b = dice();
        if (dice() >= specular) {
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
                float pdf;
                const float f = surface.evaluate(out, surface.choose(out, dice), pdf).x();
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

struct Hit {
    float t = std::numeric_limits<float>::max();
    Vec3 face, normal;           ///< Normal de la cara y normal suavizada, hacia fuera.
    const Material* material = nullptr;
    int32_t triangle = -1;       ///< En las bolas y el suelo, -1.
    float u = 0, v = 0;          ///< Lugar dentro del triángulo.
    float lightPdf = 0;  ///< Por unidad de área, si es una luz que se busca a propósito.
};

}  // namespace

const GlossTable& glossTable() {
    static const GlossTable table = makeGlossTable();
    return table;
}

struct PathTracer::Impl : TracerScene {
    Bvh mesh;
    std::unique_ptr<GpuTracer> gpu;  ///< Nulo si se calcula en el procesador.
    std::string deviceName, gpuProblem;
    // Resultado
    int samples = 0;
    std::vector<Vec3> color, albedo, normal;
    std::vector<float> squares, depth, alpha, usual;  ///< `usual`: distancia más vista en cada píxel.
    std::vector<int32_t> votes;

    Impl(const Geometry& g, const OrbitCamera& view, int w, int h, bool clear, RenderDevice device) : TracerScene(g, view, w, h, clear) {
        if (device != RenderDevice::Cpu) {
            try {
                gpu = std::make_unique<GpuTracer>(*this, device == RenderDevice::Gpu);
                deviceName = gpu->deviceName();
            } catch (const std::runtime_error& e) {
                gpuProblem = e.what();
            } catch (const std::bad_alloc&) {
                gpuProblem = "No hay memoria para preparar la escena de la tarjeta gráfica";
            }
        }
        if (!gpu) prepareCpu();
        const size_t n = size_t(w) * size_t(h);
        color.assign(n, Vec3::Zero());
        albedo = normal = color;
        squares.assign(n, 0);
        depth = alpha = squares;
        usual.assign(n, std::numeric_limits<float>::infinity());
        votes.assign(n, 0);
    }

    void prepareCpu() {
        deviceName = "Procesador";
        mesh = Bvh(positions, tris);
        for (Smoke& s : smokes) s.prepareCpu();
    }

    /// Lugar de la imagen que toca en un punto de un triángulo.
    Vec2 imageAt(size_t i, float u, float v) const {
        return map->at(size_t(triMaterial[i]), map->rest(tris[i][0]) * (1 - u - v) + map->rest(tris[i][1]) * u + map->rest(tris[i][2]) * v);
    }

    /// Material de un triángulo con el color y la rugosidad de sus imágenes, y la pintura encima.
    Material painted(size_t i, float u, float v) const {
        Material m = materials[size_t(triMaterial[i])];
        if (m.texture || m.roughTexture) {
            const Vec2 at = imageAt(i, u, v);
            if (m.texture) m.color = m.color.cwiseProduct(linear(images[size_t(m.texture)]->sample(at)));
            // El verde es la claridad en una imagen gris, y la rugosidad en las de GLTF.
            if (m.roughTexture) m.roughness *= images[size_t(m.roughTexture)]->sample(at).y();
        }
        if (!paint.empty()) {
            const Vec4 p = paint[size_t(tris[i][0])] * (1 - u - v) + paint[size_t(tris[i][1])] * u + paint[size_t(tris[i][2])] * v;
            const float amount = p.w();
            if (amount > 1e-6f) m.color = mix(m.color, linear((p.head<3>() / amount).cwiseMin(1.f)), std::min(amount, 1.f));
        }
        return m;
    }

    /// Cuánto cambia la coordenada de la imagen al avanzar por cada lado de un triángulo.
    std::pair<Vec2, Vec2> imageChange(size_t i, float u, float v) const {
        const Vec2 at = imageAt(i, u, v);
        constexpr float kStep = 1.f / 256;
        const float turn = map->turnLength(size_t(triMaterial[i]));
        const auto change = [&](float du, float dv) {
            Vec2 d = imageAt(i, u + du, v + dv) - at;
            if (turn != 0) d.x() -= std::round(d.x() / turn) * turn;
            return Vec2(d / kStep);
        };
        return {change(kStep, 0), change(0, kStep)};
    }

    /// Normal cambiada por el mapa de normales.
    Vec3 detailed(const Hit& hit) const {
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
        const Vec3 c = images[size_t(m.normalTexture)]->sample(imageAt(i, hit.u, hit.v)) * (255 / 127.5f) - Vec3::Constant(128 / 127.5f);
        const Vec3 bent = (sideways * c.x() * m.normalAmount + upward * c.y() * m.normalAmount + n * std::max(c.z(), 0.01f)).normalized();
        return bent.allFinite() && bent.dot(hit.face) > 0.05f ? bent : hit.normal;
    }

    /// Normal inclinada por la imagen de relieve.
    Vec3 embossed(const Hit& hit) const {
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

    Vec3 skyLight(const Vec3& d) const {
        return d.y() < 0 ? Vec3(horizon * 0.6f) : mix(horizon, zenith, std::sqrt(d.y()));
    }

    Hit closest(const Ray& ray) const {
        Hit hit;
        hit.t = ray.maxT;
        if (const RayHit r = mesh.closest(ray)) {
            const auto i = size_t(r.triangle);
            const Vec3 &a = positions[size_t(tris[i][0])], &b = positions[size_t(tris[i][1])], &c = positions[size_t(tris[i][2])];
            hit.t = r.t;
            hit.face = (b - a).cross(c - a).normalized();
            hit.normal = (corners[3 * i] * (1 - r.u - r.v) + corners[3 * i + 1] * r.u + corners[3 * i + 2] * r.v).normalized();
            if (!(hit.normal.dot(hit.face) > 0)) hit.normal = hit.face;
            hit.material = &materials[size_t(triMaterial[i])];
            hit.lightPdf = lampPdf[i];
            hit.triangle = r.triangle;
            hit.u = r.u;
            hit.v = r.v;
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
    Vec3 passes(Ray ray, Dice& dice) const {
        Vec3 through = Vec3::Ones();
        float thickness = 0;
        for (const Smoke& s : smokes)
            if (s.march(ray, 20, dice(), thickness, nullptr) >= 0) return Vec3::Zero();
        for (int i = 0; i < 24; ++i) {
            const Hit hit = closest(ray);
            if (!hit.material) return through * std::exp(-thickness);
            if (hit.material->glass <= 0) break;
            const float c = std::abs(hit.normal.dot(ray.direction));
            through = through.cwiseProduct(hit.triangle >= 0 ? painted(size_t(hit.triangle), hit.u, hit.v).color : hit.material->color) * (hit.material->glass * (1 - (0.03f + 0.97f * std::pow(1 - c, 5.f))));
            if (luminance(through) < 1e-3f) break;
            const float moved = hit.t + epsilon * 4;
            ray.origin += ray.direction * moved;
            if (ray.maxT < 1e30f) ray.maxT -= moved;
            if (!(ray.maxT > 0)) return through * std::exp(-thickness);
        }
        return Vec3::Zero();
    }

    /// Luz directa del sol y de las lámparas que sale hacia quien mira.
    /// `reflects(dirección, pdf)` dice qué parte de la que llega de ahí lo hace.
    template <class Reflects>
    Vec3 directLight(const Vec3& p, const Reflects& reflects, Dice& dice) const {
        Vec3 light = Vec3::Zero();
        float pdf;
        if (scene.sun > 0) {
            // Uno tras otro: el orden en que se calculan los argumentos cambia con el compilador.
            const float b = dice(), a = dice();
            const Vec3 d = Frame(sunDirection).toWorld(inCone(a, b, sunCosine));
            const Vec3 f = reflects(d, pdf);
            if (luminance(f) > 0) light += f.cwiseProduct(sunLight).cwiseProduct(passes({p, d}, dice)) * kPiF;
        }
        if (!lamps.empty()) {
            const float pick = dice() * lampSums.back();
            const auto n = std::min(size_t(std::upper_bound(lampSums.begin(), lampSums.end(), pick) - lampSums.begin()), lamps.size() - 1);
            const auto i = size_t(lamps[n]);
            const float r = std::sqrt(dice()), s = dice();
            const Vec3 &a = positions[size_t(tris[i][0])], &b = positions[size_t(tris[i][1])], &c = positions[size_t(tris[i][2])];
            const Vec3 q = a * (1 - r) + b * (r * (1 - s)) + c * (r * s), to = q - p;
            const float distance = to.norm();
            if (distance > epsilon * 10) {
                const Vec3 d = to / distance;
                const float cosine = std::abs((b - a).cross(c - a).normalized().dot(d));
                const Vec3 f = reflects(d, pdf);
                if (cosine > 1e-4f && luminance(f) > 0) {
                    const float lamp = lampPdf[i] * distance * distance / cosine;
                    const Material m = painted(i, r * (1 - s), r * s);
                    light += f.cwiseProduct(m.color).cwiseProduct(passes({p, d, distance * 0.999f - epsilon * 4}, dice)) *
                             (m.emission * power(lamp, pdf) / lamp);
                }
            }
        }
        return light;
    }

    Vec3 trace(Ray ray, Dice& dice, PixelSample& seen) const {
        Vec3 light = Vec3::Zero(), carried = Vec3::Ones();
        bool clear = true;    ///< Desde la cámara solo se ha pasado por vidrio.
        bool counted = false; ///< Las lámparas ya se han sumado aparte, con probabilidad `pdf`.
        float pdf = 0;
        const auto add = [&](const Vec3& l, int bounce) {
            Vec3 c = carried.cwiseProduct(l);
            // Limita los puntos sueltos muy brillantes de la luz indirecta.
            if (const float m = c.maxCoeff(); bounce > 0 && m > 8) c *= 8 / m;
            light += c;
        };
        for (int bounce = 0; bounce < kBounces; ++bounce) {
            Hit hit = closest(ray);
            Material skinned;
            if (hit.triangle >= 0 && (hit.material->usesImages() || !paint.empty())) {
                skinned = painted(size_t(hit.triangle), hit.u, hit.v);
                if (skinned.bumpTexture) hit.normal = embossed(hit);
                if (skinned.normalTexture) hit.normal = detailed(hit);
                hit.material = &skinned;
            }
            if (bounce == 0 && hit.material) {
                // Se anota lo primero que se ve, sin azar, aunque haya humo delante.
                if (hit.material->glass <= 0) seen.albedo = hit.material->color.cwiseMax(0.02f);
                seen.normal = hit.normal;
                seen.depth = hit.t;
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
                add(directLight(p, phase, dice), bounce);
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
                } else {
                    const Frame frame(n);
                    const Vec3 out = frame.toLocal(-ray.direction);
                    Surface surface(m, m.color, out.z());
                    surface.boost += surface.f0 * (1 / glossAt(out.z(), surface.alpha) - 1);
                    const auto reflects = [&](const Vec3& d, float& density) {
                        density = 0;
                        return d.dot(face) > 0 ? surface.evaluate(out, frame.toLocal(d), density) : Vec3(Vec3::Zero());
                    };
                    const Vec3 origin = p + face * epsilon;
                    add(directLight(origin, reflects, dice), bounce);
                    const Vec3 d = frame.toWorld(surface.choose(out, dice)).normalized();
                    const Vec3 f = reflects(d, pdf);
                    if (!(pdf > 0)) break;
                    carried = carried.cwiseProduct(f / pdf);
                    ray = {origin, d};
                    clear = false;
                    counted = true;
                }
            }
            if (bounce >= 2) {
                const float survive = std::clamp(carried.maxCoeff(), 0.05f, 0.95f);
                if (dice() >= survive) break;
                carried /= survive;
            }
        }
        return light;
    }

    bool addSample(std::stop_token stop) {
        const size_t n = color.size();
        std::vector<PixelSample> pass(n);
        const SampleKey key{uint64_t(samples)};
        if (gpu) {
            try {
                if (!gpu->sample(key, pass, stop)) return false;
            } catch (const std::runtime_error& e) {
                // Lo ya acumulado vale: se sigue en el procesador desde aquí.
                gpuProblem = e.what();
                gpu.reset();
                prepareCpu();
            }
        }
        if (!gpu) tracePass(key, pass, stop);
        if (stop.stop_requested()) return false;
        tbb::parallel_for(tbb::blocked_range<size_t>(0, n, 4096), [&](const tbb::blocked_range<size_t>& range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                const PixelSample& s = pass[i];
                const Vec3 c = s.light.allFinite() ? s.light : Vec3(Vec3::Zero());
                color[i] += c;
                const float l = luminance(c);
                squares[i] += l * l;
                albedo[i] += s.albedo;
                if (s.normal.allFinite()) normal[i] += s.normal;
                depth[i] += s.depth;
                alpha[i] += s.alpha;
                // Por votación, sin guardar todas: gana la distancia que ve la mayoría de las muestras.
                const float d = s.depth > 0 ? s.depth : std::numeric_limits<float>::infinity();
                const bool same = d == usual[i] || std::abs(d - usual[i]) < 0.03f * d;
                if (same) ++votes[i];
                else if (votes[i] > 0) --votes[i];
                else {
                    usual[i] = d;
                    votes[i] = 1;
                }
            }
        });
        ++samples;
        return true;
    }

    void tracePass(const SampleKey& key, std::vector<PixelSample>& pass, const std::stop_token& stop) const {
        const auto sample = uint64_t(samples);
        tbb::parallel_for(0, height, [&](int y) {
            if (stop.stop_requested()) return;
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * size_t(width) + size_t(x);
                Dice dice(i, sample), fixed(i, ~0ull);
                const auto spread = [&](float advance) {
                    const float v = fixed() + advance;
                    return v - std::floor(v);
                };
                const float px = float(x) + spread(key.x), py = float(y) + spread(key.y);
                const float sx = (2 * px - float(width)) / float(height), sy = 1 - 2 * py / float(height);
                Vec3 d = forward + (right * sx + up * sy) * scaleY, origin = eye;
                if (scene.aperture > 0) {
                    const float r = scene.aperture * std::sqrt(dice()), t = 2 * kPiF * dice();
                    const Vec3 lens = right * (r * std::cos(t)) + up * (r * std::sin(t));
                    d = d * focus - lens;
                    origin += lens;
                }
                pass[i].light = trace({origin, d.normalized()}, dice, pass[i]);
            }
        });
    }

    /// Suaviza el grano sin cruzar bordes, guiándose por el color, la forma y el
    /// ruido que se ha medido en cada píxel. Con fondo transparente, el color no
    /// va multiplicado por la opacidad.
    /// Con la red neuronal; si falta su archivo, a la manera sencilla.
    std::vector<Vec3> cleaned(std::stop_token stop) const {
        const auto count = float(samples);
        RenderLayers layers{width, height, color, albedo, normal};
        for (size_t i = 0; i < color.size(); ++i) {
            // Con fondo transparente solo cuentan las muestras que han dado con algo.
            const float seen = transparent ? std::max(alpha[i], 1e-3f) : count;
            layers.color[i] /= seen;
            layers.albedo[i] = (layers.albedo[i] - Vec3::Constant(count - (transparent ? alpha[i] : count))) / seen;
            layers.normal[i] /= seen;
        }
        if (transparent) spread(layers);
        try {
            return cleanRender(layers, stop);
        } catch (const std::runtime_error&) {
            return stop.stop_requested() ? color : cleanedSimply(std::move(stop));
        }
    }

    /// Continúa el objeto un poco por fuera, para que la limpieza no mezcle sus bordes con el vacío.
    void spread(RenderLayers& layers) const {
        std::vector<char> full(color.size());
        for (size_t i = 0; i < full.size(); ++i) {
            full[i] = alpha[i] > 0;
            if (!full[i]) layers.color[i] = layers.albedo[i] = layers.normal[i] = Vec3::Zero();
        }
        for (int step = 0; step < 16; ++step) {
            const std::vector<char> before = full;
            tbb::parallel_for(0, height, [&](int y) {
                for (int x = 0; x < width; ++x) {
                    const size_t i = size_t(y) * size_t(width) + size_t(x);
                    if (before[i]) continue;
                    Vec3 sums[3] = {Vec3::Zero(), Vec3::Zero(), Vec3::Zero()};
                    int found = 0;
                    for (int v = std::max(y - 1, 0); v <= std::min(y + 1, height - 1); ++v)
                        for (int u = std::max(x - 1, 0); u <= std::min(x + 1, width - 1); ++u) {
                            const size_t j = size_t(v) * size_t(width) + size_t(u);
                            if (!before[j]) continue;
                            sums[0] += layers.color[j], sums[1] += layers.albedo[j], sums[2] += layers.normal[j];
                            ++found;
                        }
                    if (!found) continue;
                    layers.color[i] = sums[0] / float(found), layers.albedo[i] = sums[1] / float(found), layers.normal[i] = sums[2] / float(found);
                    full[i] = 1;
                }
            });
        }
    }

    std::vector<Vec3> cleanedSimply(std::stop_token stop) const {
        const auto count = float(samples);
        const size_t n = color.size();
        std::vector<Vec3> now(n), next(n), base(n), direction(n);
        std::vector<float> noise(n), nextNoise(n), depths(n);
        for (size_t i = 0; i < n; ++i) {
            // Con fondo transparente solo cuentan las muestras que han dado con algo.
            const float seen = transparent ? std::max(alpha[i], 1e-3f) : count;
            base[i] = ((albedo[i] - Vec3::Constant(count - seen)) / seen).cwiseMax(0.02f);
            direction[i] = normal[i] / seen;
            depths[i] = depth[i] / seen;
            now[i] = (color[i] / seen).cwiseQuotient(base[i]);
            const float mean = luminance(color[i]) / count, scale = std::max(luminance(base[i]), 0.02f);
            noise[i] = samples > 1 ? std::max(squares[i] / count - mean * mean, 0.f) / (count - 1) / (scale * scale) : 1.f;
        }
        // Los puntos sueltos muy brillantes no se pueden repartir: se igualan a su entorno.
        std::vector<Vec3> raw = now;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * size_t(width) + size_t(x);
                const float l = luminance(raw[i]);
                if (std::sqrt(noise[i]) < 0.2f * l) continue;
                float limit = 0;
                for (int v = std::max(y - 1, 0); v <= std::min(y + 1, height - 1); ++v)
                    for (int u = std::max(x - 1, 0); u <= std::min(x + 1, width - 1); ++u)
                        if (u != x || v != y) limit = std::max(limit, luminance(raw[size_t(v) * size_t(width) + size_t(u)]));
                if (l > limit && limit > 0) now[i] *= limit / l;
            }
        const float kernel[3] = {0.375f, 0.25f, 0.0625f};
        for (int step = 1; step <= 16; step *= 2) {
            tbb::parallel_for(0, height, [&](int y) {
                if (stop.stop_requested()) return;
                for (int x = 0; x < width; ++x) {
                    const size_t i = size_t(y) * size_t(width) + size_t(x);
                    // El ruido medido también es ruidoso: se promedia con sus vecinos.
                    float around = 0, weights = 0;
                    for (int v = std::max(y - 1, 0); v <= std::min(y + 1, height - 1); ++v)
                        for (int u = std::max(x - 1, 0); u <= std::min(x + 1, width - 1); ++u) {
                            around += noise[size_t(v) * size_t(width) + size_t(u)];
                            ++weights;
                        }
                    const float tolerance = 3 * std::sqrt(around / weights) + 1e-4f, l = luminance(now[i]);
                    Vec3 sum = Vec3::Zero();
                    float total = 0, spread = 0;
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dx = -2; dx <= 2; ++dx) {
                            const int u = x + dx * step, v = y + dy * step;
                            if (u < 0 || v < 0 || u >= width || v >= height) continue;
                            const size_t j = size_t(v) * size_t(width) + size_t(u);
                            const float exponent = std::abs(luminance(now[j]) - l) / tolerance +
                                                   (base[j] - base[i]).squaredNorm() * 200 + (direction[j] - direction[i]).squaredNorm() * 12 +
                                                   std::abs(depths[j] - depths[i]) / (0.02f * float(step) * std::max(std::max(depths[i], depths[j]), 1e-3f));
                            const float w = kernel[std::abs(dx)] * kernel[std::abs(dy)] * std::exp(-exponent) * (transparent ? alpha[j] / count : 1.f);
                            sum += now[j] * w;
                            total += w;
                            spread += w * w * noise[j];
                        }
                    if (!(total > 0)) {
                        next[i] = now[i];
                        nextNoise[i] = noise[i];
                        continue;
                    }
                    next[i] = sum / total;
                    nextNoise[i] = spread / (total * total);
                }
            });
            now.swap(next);
            noise.swap(nextNoise);
        }
        for (size_t i = 0; i < n; ++i) now[i] = now[i].cwiseProduct(base[i]);
        return now;
    }
};

PathTracer::PathTracer(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, int width, int height, bool transparent, RenderDevice device)
    : impl_(std::make_unique<Impl>(*geometry, view, width, height, transparent, device)) {}
PathTracer::~PathTracer() = default;

bool PathTracer::addSample(std::stop_token stop) { return impl_->addSample(std::move(stop)); }
int PathTracer::samples() const { return impl_->samples; }
bool PathTracer::onGpu() const { return bool(impl_->gpu); }
const std::string& PathTracer::deviceName() const { return impl_->deviceName; }
const std::string& PathTracer::gpuProblem() const { return impl_->gpuProblem; }

namespace {

/// Curva de película: las luces fuertes se comprimen en vez de quemarse.
float film(float x) {
    x = std::max(x, 0.f);
    return std::clamp(x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f), 0.f, 1.f);
}

}  // namespace

Image PathTracer::image(bool denoise, std::stop_token stop) const { return picture(denoise, std::move(stop)).image(); }

Picture PathTracer::picture(bool denoise, std::stop_token stop) const {
    const Impl& s = *impl_;
    Picture out(s.width, s.height);
    out.depth = s.usual;
    out.normal.assign(out.color.size(), Vec3::Zero());
    if (s.samples == 0) {
        std::fill(out.color.begin(), out.color.end(), Vec4::Ones());
        return out;
    }
    const std::vector<Vec3> pixels = denoise ? s.cleaned(std::move(stop)) : s.color;
    const float scale = s.brightness / (denoise ? 1.f : float(s.samples));
    tbb::parallel_for(size_t(0), pixels.size(), [&](size_t i) {
        const float alpha = s.transparent ? s.alpha[i] / float(s.samples) : 1.f;
        if (const float n = s.normal[i].norm(); n > 0) out.normal[i] = s.normal[i] / n;
        if (!(alpha > 0)) return;
        for (int k = 0; k < 3; ++k) out.color[i][k] = film(pixels[i][k] * scale / (denoise ? 1.f : alpha)) * alpha;
        out.color[i].w() = alpha;
    });
    return out;
}

}  // namespace ff
