#include "image3d/raster.h"

#include "ff/look.h"
#include "ff/texture.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace ff::image3d {

Ortho Ortho::around(const Vec3& toward, const Bounds& box, float step, int margin) {
    Ortho c;
    c.toward = toward;
    // Vista desde arriba, el fondo queda arriba; vista desde abajo, el frente.
    c.up = std::abs(toward.y()) > 0.5f ? Vec3(0, 0, -toward.y()) : Vec3(0, 1, 0);
    c.right = c.up.cross(c.toward);
    c.step = step;
    const Vec3 middle = box.center(), size = box.size();
    const float wide = size.dot(c.right.cwiseAbs()), tall = size.dot(c.up.cwiseAbs());
    c.width = std::max(1, int(std::ceil(wide / step))) + 2 * margin;
    c.height = std::max(1, int(std::ceil(tall / step))) + 2 * margin;
    c.left = middle.dot(c.right) - float(c.width) * step / 2;
    c.top = middle.dot(c.up) + float(c.height) * step / 2;
    return c;
}

Ortho Ortho::around(likeness::View view, const Bounds& box, float step, int margin) {
    using likeness::View;
    const Vec3 toward = view == View::Front ? Vec3(0, 0, 1) : view == View::Back ? Vec3(0, 0, -1) : view == View::Right ? Vec3(1, 0, 0) : view == View::Left ? Vec3(-1, 0, 0) : Vec3(0, 1, 0);
    return around(toward, box, step, margin);
}

Seen rasterize(const std::vector<Vec3>& points, const std::vector<Triangle>& tris, const Ortho& camera) {
    const size_t area = size_t(camera.width) * size_t(camera.height);
    Seen out;
    out.tri.assign(area, -1);
    out.depth.assign(area, -std::numeric_limits<float>::max());
    out.weights.assign(area, Vec2::Zero());
    std::vector<Vec3> flat(points.size());
    parallelFor(points.size(), 4096, [&](size_t i) {
        const Vec2 q = camera.pixel(points[i]);
        flat[i] = Vec3(q.x(), q.y(), points[i].dot(camera.toward));
    });
    // Por franjas: cada una mira solo los triángulos que la tocan.
    constexpr int kBand = 32;
    const auto bands = size_t((camera.height + kBand - 1) / kBand);
    std::vector<std::vector<int32_t>> bins(bands);
    for (size_t t = 0; t < tris.size(); ++t) {
        const float a = flat[size_t(tris[t][0])].y(), b = flat[size_t(tris[t][1])].y(), c = flat[size_t(tris[t][2])].y();
        const float low = std::max(std::min({a, b, c}), 0.f), high = std::min(std::max({a, b, c}), float(camera.height - 1));
        if (!(low <= high)) continue;
        for (int k = int(low) / kBand; k <= int(high) / kBand; ++k) bins[size_t(k)].push_back(int32_t(t));
    }
    parallelFor(bands, 1, [&](size_t band) {
        const int from = int(band) * kBand, to = std::min(from + kBand, camera.height);
        for (const int32_t t : bins[band]) {
            const Vec3 &a = flat[size_t(tris[size_t(t)][0])], &b = flat[size_t(tris[size_t(t)][1])], &c = flat[size_t(tris[size_t(t)][2])];
            const double area2 = double(b.x() - a.x()) * double(c.y() - a.y()) - double(b.y() - a.y()) * double(c.x() - a.x());
            if (std::abs(area2) < 1e-12) continue;
            const int x0 = std::max(0, int(std::ceil(std::min({a.x(), b.x(), c.x()})))), x1 = std::min(camera.width - 1, int(std::floor(std::max({a.x(), b.x(), c.x()}))));
            const int y0 = std::max(from, int(std::ceil(std::min({a.y(), b.y(), c.y()})))), y1 = std::min(to - 1, int(std::floor(std::max({a.y(), b.y(), c.y()}))));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const double px = x - double(a.x()), py = y - double(a.y());
                    const double v = (px * double(c.y() - a.y()) - py * double(c.x() - a.x())) / area2, w = (double(b.x() - a.x()) * py - double(b.y() - a.y()) * px) / area2;
                    if (v < -1e-7 || w < -1e-7 || v + w > 1 + 1e-7) continue;
                    const auto depth = float(double(a.z()) + v * double(b.z() - a.z()) + w * double(c.z() - a.z()));
                    const size_t i = size_t(y) * size_t(camera.width) + size_t(x);
                    if (depth <= out.depth[i]) continue;  // a igual distancia, el primero
                    out.depth[i] = depth, out.tri[i] = t, out.weights[i] = Vec2(float(v), float(w));
                }
        }
    });
    return out;
}

std::vector<Vec3> surfaceColors(const Geometry& g, const TriMesh& mesh, const Seen& seen) {
    std::vector<Vec3> out(seen.tri.size(), Vec3::Zero());
    const Materials materials(g);
    const TextureMap map(g);
    std::vector<Material> ofPrim(g.primCount());
    parallelFor(ofPrim.size(), 1024, [&](size_t i) { ofPrim[i] = materials.prim(i); });
    std::map<int32_t, std::shared_ptr<const Texture>> images;
    for (const Material& m : ofPrim)
        if (m.texture) images.try_emplace(m.texture);
    for (auto& [id, image] : images) image = textures::get(id);
    const auto* paint = g.points.find<Vec3>(attr::paint);
    const auto* amount = g.points.find<float>(attr::paintAmount);
    parallelFor(out.size(), 2048, [&](size_t i) {
        if (seen.tri[i] < 0) return;
        const auto t = size_t(seen.tri[i]);
        const auto prim = size_t(mesh.sourcePrim[t]);
        const Triangle& tri = mesh.tris[t];
        const float w[3] = {1 - seen.weights[i].x() - seen.weights[i].y(), seen.weights[i].x(), seen.weights[i].y()};
        const Material& m = ofPrim[prim];
        Vec3 c = m.color;
        if (const auto it = images.find(m.texture); m.texture && it != images.end() && it->second) {
            Vec3 rest = Vec3::Zero();
            for (size_t k = 0; k < 3; ++k) rest += map.rest(tri[k]) * w[k];
            c = c.cwiseProduct(it->second->sample(map.at(prim, rest)));
        }
        if (paint && amount) {
            Vec3 p = Vec3::Zero();
            float a = 0;
            for (size_t k = 0; k < 3; ++k) p += (*paint)[size_t(tri[k])] * w[k], a += (*amount)[size_t(tri[k])] * w[k];
            c = c * (1 - a) + p;
        }
        out[i] = c.cwiseMax(0.f).cwiseMin(1.f);
    });
    return out;
}

}  // namespace ff::image3d
