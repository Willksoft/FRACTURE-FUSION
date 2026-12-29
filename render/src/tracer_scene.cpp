#include "tracer_scene.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ff {

namespace {

constexpr float kFireLight = 20;

}  // namespace

SampleKey::SampleKey(uint64_t sample) : dice(Dice::keyOf(sample)), fixed(Dice::keyOf(~0ull)) {
    // Las muestras de un píxel se reparten por igual (sucesión R2): bordes más suaves con menos.
    const auto spread = [&](double ratio) {
        const double v = ratio * double(sample + 1);
        return float(v - std::floor(v));
    };
    x = spread(0.7548776662466927);
    y = spread(0.5698402909980532);
}

Smoke::Smoke(std::shared_ptr<const Volume> from)
    : volume(std::move(from)), lo(volume->origin), hi(volume->origin + volume->extent()), color(linear(volume->color)), voxel(volume->voxel),
      nx(volume->size[0]), ny(volume->size[1]), nz(volume->size[2]), bx(nx / 8 + 1), by(ny / 8 + 1), bz(nz / 8 + 1),
      busy(size_t(bx) * size_t(by) * size_t(bz), 0) {
    const Volume& v = *volume;
    for (int k = 0; k < nz; ++k)
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const size_t n = v.index(i, j, k);
                if (v.density[n] == 0 && v.heat[n] == 0) continue;
                for (int z = std::max(k / 8 - 1, 0); z <= std::min(k / 8 + 1, bz - 1); ++z)
                    for (int y = std::max(j / 8 - 1, 0); y <= std::min(j / 8 + 1, by - 1); ++y)
                        for (int x = std::max(i / 8 - 1, 0); x <= std::min(i / 8 + 1, bx - 1); ++x)
                            busy[size_t(x + bx * (y + by * z))] = 1;
            }
}

void Smoke::prepareCpu() {
    const Volume& v = *volume;
    thickness.resize(v.density.size());
    heat.resize(v.heat.size());
    for (int k = 0; k < nz; ++k)
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const size_t n = v.index(i, j, k);
                thickness[n] = v.densityAt(i, j, k) * v.opacity;
                heat[n] = v.heatAt(i, j, k);
            }
}

bool Smoke::cross(const Ray& ray, float& first, float& last) const {
    first = 0, last = ray.maxT;
    for (int k = 0; k < 3; ++k) {
        const float inv = 1 / ray.direction[k], a = (lo[k] - ray.origin[k]) * inv, b = (hi[k] - ray.origin[k]) * inv;
        first = std::max(first, std::min(a, b));
        last = std::min(last, std::max(a, b));
    }
    return first < last;
}

float Smoke::march(const Ray& ray, float limit, float jitter, float& depth, Vec3* light) const {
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

float Smoke::sample(const Vec3& p, float* h) const {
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

TracerScene::TracerScene(const Geometry& g, const OrbitCamera& view, int w, int h, bool clear)
    : width(w), height(h), transparent(clear), scene(SceneSettings::of(g)) {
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
    if (scene.hasCamera && scene.roll != 0) {
        const float a = scene.roll * kPiF / 180;
        const Vec3 side = right * std::cos(a) - up * std::sin(a);
        up = right * std::sin(a) + up * std::cos(a);
        right = side;
    }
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

    brightness = std::exp2(scene.exposure) * 0.4f;
}

void TracerScene::prepareObjects(const Geometry& g) {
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
    preparePaint(g);
    std::vector<uint8_t> used(positions.size(), 0);
    for (int32_t v : g.vertices()) used[size_t(v)] = 1;
    const auto* sizes = g.points.find<float>(attr::size);
    std::vector<Ball> loose;
    std::vector<Bounds> boxes;
    for (size_t i = 0; i < positions.size(); ++i) {
        if (used[i]) continue;
        const float r = sizes ? (*sizes)[i] / 2 : reach * 0.004f;
        if (!(r > 0 && r < 1e6f)) continue;
        Ball b{positions[i], r, looks.point(i), int32_t(i)};
        b.material.color = linear(b.material.color);
        loose.push_back(b);
        boxes.push_back({b.center - Vec3::Constant(r), b.center + Vec3::Constant(r)});
    }
    ballTree = BoxTree(boxes);
    for (int32_t i : ballTree.order()) balls.push_back(loose[size_t(i)]);
    for (const auto& v : g.volumes) smokes.emplace_back(v);
}

/// Los valores que no son números cuentan como 0.
void TracerScene::preparePaint(const Geometry& g) {
    const auto* colors = g.points.find<Vec3>(attr::paint);
    const auto* amounts = g.points.find<float>(attr::paintAmount);
    if (!colors || !amounts || tris.empty()) return;
    const auto clean = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f; };
    if (std::none_of(amounts->begin(), amounts->end(), [&](float a) { return clean(a) > 0; })) return;
    paint.resize(positions.size());
    for (size_t i = 0; i < paint.size(); ++i) {
        const Vec3& c = (*colors)[i];
        paint[i] = Vec4(clean(c.x()), clean(c.y()), clean(c.z()), clean((*amounts)[i]));
    }
}

void TracerScene::prepareLights() {
    const float h = scene.sunHeight * kPiF / 180, t = scene.sunTurn * kPiF / 180;
    sunDirection = Vec3(std::cos(h) * std::sin(t), std::sin(h), std::cos(h) * std::cos(t));
    sunCosine = std::cos(scene.sunSize * kPiF / 360);
    sunLight = linear(scene.sunColor) * scene.sun;
    if (scene.environment) environment = textures::get(scene.environment);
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

}  // namespace ff
