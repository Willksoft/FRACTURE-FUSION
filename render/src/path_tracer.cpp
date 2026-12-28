#include "ff/render/path_tracer.h"

#include "ff/bvh.h"
#include "ff/look.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace ff {
namespace {

constexpr float kPiF = float(kPi);
constexpr int kBounces = 10;
constexpr float kIor = 1.4f;
constexpr float kForward = 0.35f;  ///< Cuánto sigue la luz de frente al chocar con el humo.
constexpr float kFireLight = 20;

/// Secuencia rápida y repetible para cada píxel y cada muestra.
class Dice {
public:
    Dice(uint64_t pixel, uint64_t sample) : state_(mix(pixel * 0x9e3779b97f4a7c15ull ^ mix(sample + 0x632be59bd9b4e019ull))) {}
    float operator()() { return float(mix(state_ += 0x9e3779b97f4a7c15ull) >> 40) * 0x1.0p-24f; }

private:
    static uint64_t mix(uint64_t x) {
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return x ^ (x >> 31);
    }
    uint64_t state_;
};

float luminance(const Vec3& c) { return c.dot(Vec3(0.2126f, 0.7152f, 0.0722f)); }
Vec3 linear(const Vec3& c) { return toLinear(c); }
Vec3 mix(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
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

/// Parte de la luz que devuelve el brillo de microfacetas, según el ángulo y la
/// rugosidad. Lo que falta hasta 1 son rebotes entre microfacetas que la fórmula
/// no cuenta; sin compensarlo, el metal rugoso se vería demasiado oscuro.
class GlossTable {
public:
    static float at(float cosine, float alpha) {
        static const GlossTable table;
        const float x = std::clamp(cosine, 0.f, 1.f) * (kSize - 1), y = std::clamp(alpha, 0.f, 1.f) * (kSize - 1);
        const int i = std::min(int(x), kSize - 2), j = std::min(int(y), kSize - 2);
        const float a = x - float(i), b = y - float(j);
        const auto read = [&](int u, int v) { return table.values_[size_t(v * kSize + u)]; };
        return (read(i, j) * (1 - a) + read(i + 1, j) * a) * (1 - b) + (read(i, j + 1) * (1 - a) + read(i + 1, j + 1) * a) * b;
    }

private:
    static constexpr int kSize = 24;
    GlossTable() {
        for (int j = 0; j < kSize; ++j)
            for (int i = 0; i < kSize; ++i) {
                Material mirror;
                mirror.metal = 1;
                mirror.roughness = std::sqrt(float(j) / (kSize - 1));
                const float c = std::max(float(i) / (kSize - 1), 0.01f);
                const Surface surface(mirror, Vec3::Ones(), c);
                const Vec3 out(std::sqrt(1 - c * c), 0, c);
                Dice dice(uint64_t(j * kSize + i), 0);
                float sum = 0;
                constexpr int kTries = 1024;
                for (int n = 0; n < kTries; ++n) {
                    float pdf;
                    const float f = surface.evaluate(out, surface.choose(out, dice), pdf).x();
                    if (pdf > 0) sum += f / pdf;
                }
                values_[size_t(j * kSize + i)] = std::clamp(sum / kTries, 0.05f, 1.f);
            }
    }
    std::array<float, size_t(kSize) * size_t(kSize)> values_{};
};

/// Volumen con los valores listos para recorrerlo.
struct Smoke {
    Vec3 lo, hi, color;
    float voxel;
    int nx, ny, nz, bx, by, bz;
    std::vector<float> thickness, heat;
    std::vector<uint8_t> busy;  ///< Bloques de 8³ celdas con algo dentro o al lado.

    explicit Smoke(const Volume& v)
        : lo(v.origin), hi(v.origin + v.extent()), color(linear(v.color)), voxel(v.voxel), nx(v.size[0]), ny(v.size[1]), nz(v.size[2]),
          bx(nx / 8 + 1), by(ny / 8 + 1), bz(nz / 8 + 1), thickness(v.density.size()), heat(v.heat.size()),
          busy(size_t(bx) * size_t(by) * size_t(bz), 0) {
        for (int k = 0; k < nz; ++k)
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i) {
                    const size_t n = v.index(i, j, k);
                    thickness[n] = v.densityAt(i, j, k) * v.opacity;
                    heat[n] = v.heatAt(i, j, k);
                    if (v.density[n] == 0 && v.heat[n] == 0) continue;
                    for (int z = std::max(k / 8 - 1, 0); z <= std::min(k / 8 + 1, bz - 1); ++z)
                        for (int y = std::max(j / 8 - 1, 0); y <= std::min(j / 8 + 1, by - 1); ++y)
                            for (int x = std::max(i / 8 - 1, 0); x <= std::min(i / 8 + 1, bx - 1); ++x)
                                busy[size_t(x + bx * (y + by * z))] = 1;
                }
    }

    bool cross(const Ray& ray, float& first, float& last) const {
        first = 0, last = ray.maxT;
        for (int k = 0; k < 3; ++k) {
            const float inv = 1 / ray.direction[k], a = (lo[k] - ray.origin[k]) * inv, b = (hi[k] - ray.origin[k]) * inv;
            first = std::max(first, std::min(a, b));
            last = std::min(last, std::max(a, b));
        }
        return first < last;
    }

    /// Avanza por el rayo sumando grosor y luz de las llamas. Devuelve la
    /// distancia a la que el grosor supera `limit`, o un valor negativo.
    float march(const Ray& ray, float limit, float jitter, float& depth, Vec3* light) const {
        float t, last;
        if (!cross(ray, t, last)) return -1;
        const float step = voxel * 0.9f;
        for (t += jitter * step; t < last; t += step) {
            const Vec3 p = (ray.origin + ray.direction * t - lo) / voxel;
            const int i = std::clamp(int(p.x()), 0, nx - 1), j = std::clamp(int(p.y()), 0, ny - 1), k = std::clamp(int(p.z()), 0, nz - 1);
            if (!busy[size_t(i / 8 + bx * (j / 8 + by * (k / 8)))]) {
                t += step * 3;
                continue;
            }
            float h = 0;
            const float d = sample(p - Vec3::Constant(0.5f), light ? &h : nullptr);
            if (light && h > 0) {
                // De rojo oscuro a amarillo claro, según lo caliente que esté.
                *light += Vec3(1, 0.12f + 0.38f * h, 0.01f + 0.14f * h * h) * (h * h * kFireLight * step);
            }
            depth += d * step;
            if (depth >= limit) return t;
        }
        return -1;
    }

private:
    float sample(const Vec3& p, float* h) const {
        const float x = std::clamp(p.x(), 0.f, float(nx - 1)), y = std::clamp(p.y(), 0.f, float(ny - 1)), z = std::clamp(p.z(), 0.f, float(nz - 1));
        const int i = std::min(int(x), std::max(nx - 2, 0)), j = std::min(int(y), std::max(ny - 2, 0)), k = std::min(int(z), std::max(nz - 2, 0));
        const float a = x - float(i), b = y - float(j), c = z - float(k);
        const size_t n = size_t(i) + size_t(nx) * (size_t(j) + size_t(ny) * size_t(k));
        const size_t dx = nx > 1, dy = ny > 1 ? size_t(nx) : 0, dz = nz > 1 ? size_t(nx) * size_t(ny) : 0;
        const auto read = [&](const std::vector<float>& f) {
            const auto line = [&](size_t m) { return f[m] + (f[m + dx] - f[m]) * a; };
            const float low = line(n) + (line(n + dy) - line(n)) * b, high = line(n + dz) + (line(n + dz + dy) - line(n + dz)) * b;
            return low + (high - low) * c;
        };
        if (h) *h = read(heat);
        return read(thickness);
    }
};

struct Hit {
    float t = std::numeric_limits<float>::max();
    Vec3 face, normal;           ///< Normal de la cara y normal suavizada, hacia fuera.
    const Material* material = nullptr;
    int32_t triangle = -1;       ///< En las bolas y el suelo, -1.
    float u = 0, v = 0;          ///< Lugar dentro del triángulo.
    float lightPdf = 0;  ///< Por unidad de área, si es una luz que se busca a propósito.
};

struct Features {
    Vec3 albedo = Vec3::Ones(), normal = Vec3::Zero();
    float depth = 0;
    float alpha = 0;  ///< 1 si se ha encontrado algo, 0 si solo se ve el cielo.
};

}  // namespace

struct PathTracer::Impl {
    int width, height;
    bool transparent = false;
    float brightness = 1;           ///< De luz de la escena a luz de la imagen.
    std::vector<float> alpha, usual;  ///< `usual`: distancia más vista en cada píxel.
    std::vector<int32_t> votes;
    int samples = 0;
    SceneSettings scene;
    // Cámara
    Vec3 eye, right, up, forward;
    float scaleY, focus;
    // Objetos
    std::vector<Vec3> positions, corners;
    std::vector<Triangle> tris;
    std::vector<Material> materials;  ///< De cada cara, con el color ya lineal.
    std::vector<int32_t> triMaterial;
    Bvh mesh;
    std::vector<std::shared_ptr<const Texture>> images;  ///< Por número; solo las que se usan.
    Geometry skin;                                       ///< Para saber dónde cae cada imagen.
    std::unique_ptr<TextureMap> map;
    struct Ball {
        Vec3 center;
        float radius;
        Material material;
    };
    std::vector<Ball> balls;
    BoxTree ballTree;
    std::vector<Smoke> smokes;
    // Luces
    Vec3 sunDirection, sunLight, zenith, horizon;
    float sunCosine;
    std::vector<int32_t> lamps;
    std::vector<float> lampSums, lampPdf;
    Material groundMaterial;
    float groundHeight = 0, epsilon = 1e-4f, reach = 1;
    // Resultado
    std::vector<Vec3> color, albedo, normal;
    std::vector<float> squares, depth;

    Impl(const Geometry& g, const OrbitCamera& view, int w, int h) : width(w), height(h), scene(SceneSettings::of(g)) {
        if (w < 1 || h < 1 || w > 16384 || h > 16384) throw std::invalid_argument("El tamaño de la imagen debe estar entre 1 y 16384 píxeles");
        eye = view.position();
        Vec3 target = view.target;
        float fov = view.fov;
        if (scene.hasCamera && (scene.camera - scene.target).norm() > 1e-4f) {
            eye = scene.camera;
            target = scene.target;
            fov = scene.fov * kPiF / 180;
        }
        focus = (target - eye).norm();
        forward = (target - eye) / focus;
        right = forward.cross(Vec3::UnitY());
        right = right.norm() > 1e-4f ? Vec3(right.normalized()) : Vec3(Vec3::UnitX());
        up = right.cross(forward);
        scaleY = std::tan(fov / 2);

        const Bounds bounds = g.bounds();
        reach = std::max(bounds.valid() ? bounds.diagonal() : 1.f, 1e-3f);
        epsilon = 1e-5f * std::max(reach, bounds.valid() ? bounds.center().norm() : 0.f) + 1e-6f;
        prepareObjects(g);
        prepareLights();
        if (scene.autoGround) scene.groundHeight = bounds.valid() ? bounds.min.y() : 0;
        groundHeight = scene.groundHeight - epsilon * 2;  // para no coincidir con lo que apoya en él
        groundMaterial.color = linear(scene.groundColor);
        groundMaterial.roughness = 0.8f;

        const size_t n = size_t(w) * size_t(h);
        color.assign(n, Vec3::Zero());
        albedo = normal = color;
        squares.assign(n, 0);
        depth = alpha = squares;
        usual.assign(n, std::numeric_limits<float>::infinity());
        votes.assign(n, 0);
        brightness = std::exp2(scene.exposure) * 0.4f;
    }

    void prepareObjects(const Geometry& g) {
        const Materials looks(g);
        const TriMesh m = triangulate(g);
        positions = g.positions();
        tris = m.tris;
        triMaterial = m.sourcePrim;
        corners = cornerNormals(g, m);
        materials.resize(g.primCount());
        for (size_t i = 0; i < materials.size(); ++i) {
            materials[i] = looks.prim(i);
            materials[i].color = linear(materials[i].color);
            for (int32_t* id : {&materials[i].texture, &materials[i].roughTexture, &materials[i].bumpTexture, &materials[i].normalTexture}) {
                if (*id <= 0) continue;
                if (size_t(*id) >= images.size()) images.resize(size_t(*id) + 1);
                auto& image = images[size_t(*id)];
                if (!image) image = textures::get(*id);
                if (!image) *id = 0;
            }
        }
        if (!images.empty()) {
            skin = g;
            map = std::make_unique<TextureMap>(skin);
        }
        mesh = Bvh(positions, tris);
        std::vector<uint8_t> used(positions.size(), 0);
        for (int32_t v : g.vertices()) used[size_t(v)] = 1;
        const auto* sizes = g.points.find<float>(attr::size);
        std::vector<Ball> loose;
        std::vector<Bounds> boxes;
        for (size_t i = 0; i < positions.size(); ++i) {
            if (used[i]) continue;
            const float r = sizes ? (*sizes)[i] / 2 : reach * 0.004f;
            if (!(r > 0 && r < 1e6f)) continue;
            Ball b{positions[i], r, looks.point(i)};
            b.material.color = linear(b.material.color);
            loose.push_back(b);
            boxes.push_back({b.center - Vec3::Constant(r), b.center + Vec3::Constant(r)});
        }
        ballTree = BoxTree(boxes);
        for (int32_t i : ballTree.order()) balls.push_back(loose[size_t(i)]);
        for (const auto& v : g.volumes) smokes.emplace_back(*v);
    }

    void prepareLights() {
        const float h = scene.sunHeight * kPiF / 180, t = scene.sunTurn * kPiF / 180;
        sunDirection = Vec3(std::cos(h) * std::sin(t), std::sin(h), std::cos(h) * std::cos(t));
        sunCosine = std::cos(scene.sunSize * kPiF / 360);
        sunLight = linear(scene.sunColor) * scene.sun;
        zenith = linear(scene.skyColor) * scene.sky;
        horizon = mix(linear(scene.skyColor), Vec3::Ones(), 0.55f) * scene.sky;
        double total = 0;
        lampPdf.assign(tris.size(), 0);
        for (size_t i = 0; i < tris.size(); ++i) {
            const Material& m = materials[size_t(triMaterial[i])];
            if (!(m.emission > 0)) continue;
            const Vec3 &a = positions[size_t(tris[i][0])], &b = positions[size_t(tris[i][1])], &c = positions[size_t(tris[i][2])];
            const float area = (b - a).cross(c - a).norm() / 2, weight = area * m.emission * luminance(m.color);
            if (!(weight > 0)) continue;
            lamps.push_back(int32_t(i));
            lampSums.push_back(float(total += weight));
            lampPdf[i] = weight / area;
        }
        for (float& p : lampPdf) p /= float(std::max(total, 1e-20));
    }

    /// Lugar de la imagen que toca en un punto de un triángulo.
    Vec2 imageAt(size_t i, float u, float v) const {
        return map->at(size_t(triMaterial[i]), map->rest(tris[i][0]) * (1 - u - v) + map->rest(tris[i][1]) * u + map->rest(tris[i][2]) * v);
    }

    /// Material de un triángulo con el color y la rugosidad de sus imágenes.
    Material painted(size_t i, float u, float v) const {
        Material m = materials[size_t(triMaterial[i])];
        if (!m.texture && !m.roughTexture) return m;
        const Vec2 at = imageAt(i, u, v);
        if (m.texture) m.color = m.color.cwiseProduct(linear(images[size_t(m.texture)]->sample(at)));
        // El verde es la claridad en una imagen gris, y la rugosidad en las de GLTF.
        if (m.roughTexture) m.roughness *= images[size_t(m.roughTexture)]->sample(at).y();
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
        Vec3 right = (e1 * d2.y() - e2 * d1.y()) * turned, up = (e2 * d1.x() - e1 * d2.x()) * turned;
        right = (right - n * n.dot(right)).normalized();
        up = (up - n * n.dot(up)).normalized();
        const Vec3 c = images[size_t(m.normalTexture)]->sample(imageAt(i, hit.u, hit.v)) * (255 / 127.5f) - Vec3::Constant(128 / 127.5f);
        const Vec3 bent = (right * c.x() * m.normalAmount + up * c.y() * m.normalAmount + n * std::max(c.z(), 0.01f)).normalized();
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
            const Vec3 d = Frame(sunDirection).toWorld(inCone(dice(), dice(), sunCosine));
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

    Vec3 trace(Ray ray, Dice& dice, Features& seen) const {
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
            if (hit.triangle >= 0 && (hit.material->texture || hit.material->roughTexture || hit.material->bumpTexture || hit.material->normalTexture)) {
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
                const float t = s.march(segment, -std::log(1 - dice()), dice(), thickness, &flames);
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
                    surface.boost += surface.f0 * (1 / GlossTable::at(out.z(), surface.alpha) - 1);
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
        std::vector<Vec3> pass(n);
        std::vector<Features> seen(n);
        const auto sample = uint64_t(samples);
        tbb::parallel_for(0, height, [&](int y) {
            if (stop.stop_requested()) return;
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * size_t(width) + size_t(x);
                Dice dice(i, sample);
                // Las muestras de un píxel se reparten por igual (sucesión R2): bordes más suaves con menos.
                Dice fixed(i, ~0ull);
                const auto spread = [&](double ratio) {
                    const double v = double(fixed()) + ratio * double(sample + 1);
                    return float(v - std::floor(v));
                };
                const float px = float(x) + spread(0.7548776662466927), py = float(y) + spread(0.5698402909980532);
                const float sx = (2 * px - float(width)) / float(height), sy = 1 - 2 * py / float(height);
                Vec3 d = forward + (right * sx + up * sy) * scaleY, origin = eye;
                if (scene.aperture > 0) {
                    const float r = scene.aperture * std::sqrt(dice()), t = 2 * kPiF * dice();
                    const Vec3 lens = right * (r * std::cos(t)) + up * (r * std::sin(t));
                    d = d * focus - lens;
                    origin += lens;
                }
                const Vec3 c = trace({origin, d.normalized()}, dice, seen[i]);
                pass[i] = c.allFinite() ? c : Vec3(Vec3::Zero());
            }
        });
        if (stop.stop_requested()) return false;
        for (size_t i = 0; i < n; ++i) {
            color[i] += pass[i];
            const float l = luminance(pass[i]);
            squares[i] += l * l;
            albedo[i] += seen[i].albedo;
            normal[i] += seen[i].normal;
            depth[i] += seen[i].depth;
            alpha[i] += seen[i].alpha;
            // Por votación, sin guardar todas: gana la distancia que ve la mayoría de las muestras.
            const float d = seen[i].depth > 0 ? seen[i].depth : std::numeric_limits<float>::infinity();
            const bool same = d == usual[i] || std::abs(d - usual[i]) < 0.03f * d;
            if (same) ++votes[i];
            else if (votes[i] > 0) --votes[i];
            else {
                usual[i] = d;
                votes[i] = 1;
            }
        }
        ++samples;
        return true;
    }

    /// Suaviza el grano sin cruzar bordes, guiándose por el color, la forma y el
    /// ruido que se ha medido en cada píxel. Con fondo transparente, el color no
    /// va multiplicado por la opacidad.
    std::vector<Vec3> cleaned(std::stop_token stop) const {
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

PathTracer::PathTracer(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, int width, int height, bool transparent)
    : impl_(std::make_unique<Impl>(*geometry, view, width, height)) {
    impl_->transparent = transparent;
}
PathTracer::~PathTracer() = default;

bool PathTracer::addSample(std::stop_token stop) { return impl_->addSample(std::move(stop)); }
int PathTracer::samples() const { return impl_->samples; }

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
    out.normal.resize(out.color.size());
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
