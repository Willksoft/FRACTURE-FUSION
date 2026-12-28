#include "ff/render/render_mesh.h"

#include "ff/look.h"
#include "ff/mesh_ops.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>

namespace ff {
namespace {

using Color = std::array<uint8_t, 4>;

Color rgb(double r, double g, double b) {
    const auto byte = [](double v) { return uint8_t(std::lround(std::clamp(v, 0.0, 1.0) * 255)); };
    return {byte(r), byte(g), byte(b), 255};
}

Color hsv(double h, double s, double v) {
    const auto channel = [&](double shift) {
        const double k = std::fmod(shift + h * 6, 6.0);
        return v - v * s * std::clamp(std::min(k, 4 - k), 0.0, 1.0);
    };
    return rgb(channel(5), channel(3), channel(1));
}

Color shown(const Material& m) {
    const Vec3 c = m.color * (1 + std::min(m.emission, 1.f) * 0.5f);
    return rgb(c.x(), c.y(), c.z());
}

RenderVertex makeVertex(const Vec3& p, const Vec3& n, const Color& c) {
    RenderVertex v;
    for (int k = 0; k < 3; ++k) {
        v.position[k] = p[k];
        v.normal[k] = int16_t(std::lround(std::clamp(n[k], -1.f, 1.f) * 32767));
    }
    v.normal[3] = 0;
    std::copy(c.begin(), c.end(), v.color);
    return v;
}

}  // namespace

RenderMesh buildRenderMesh(const Geometry& g, const RenderMeshOptions& options) {
    RenderMesh out;
    out.volumes = g.volumes;
    out.bounds = g.bounds();
    const auto& points = g.positions();
    const auto* pieces = g.prims.find<int32_t>(attr::piece);
    const auto* insides = g.prims.find<int32_t>(attr::inside);

    const TriMesh mesh = triangulate(g);
    const std::vector<Vec3> corners = cornerNormals(g, mesh, options.smoothAngle);
    const Materials materials(g);
    // Capa de cada imagen, en el orden en que aparecen. Vulkan asegura 256.
    std::map<int32_t, int16_t> layers;
    if (options.color == ColorMode::Material && (g.prims.has("texture") || g.prims.has("normal_texture")))
        for (size_t i = 0; i < g.primCount() && out.textures.size() < 256; ++i) {
            const Material m = materials.prim(i);
            for (const int32_t id : {m.texture, m.normalTexture}) {
                if (id <= 0 || layers.contains(id) || out.textures.size() >= 256) continue;
                const auto image = textures::get(id);
                if (image) out.textures.push_back(image);
                layers[id] = image ? int16_t(out.textures.size()) : int16_t(0);
            }
        }
    const std::vector<Vec2> uvs = out.textures.empty() ? std::vector<Vec2>() : cornerUvs(g);
    out.triangles.resize(mesh.tris.size() * 3);
    tbb::parallel_for(size_t(0), mesh.tris.size(), [&](size_t t) {
        const auto prim = size_t(mesh.sourcePrim[t]);
        Color color;
        int16_t layer = 0;
        uint8_t detail = 0;
        if (options.color == ColorMode::Pieces) {
            const bool cut = insides && (*insides)[prim] != 0;
            color = hsv(pieceSpread(pieces ? (*pieces)[prim] : -1), cut ? 0.75 : 0.5, cut ? 0.7 : 0.92);
        } else {
            const Material m = materials.prim(prim);
            color = shown(m);
            if (const auto it = layers.find(m.texture); it != layers.end()) layer = it->second;
            // Cabe en el cuarto byte del color, que en los triángulos no se usa.
            if (const auto it = layers.find(m.normalTexture); it != layers.end() && it->second < 256) detail = uint8_t(it->second);
        }
        const auto polygon = g.prim(prim);
        for (size_t k = 0; k < 3; ++k) {
            const int32_t v = mesh.tris[t][k];
            RenderVertex& vertex = out.triangles[3 * t + k] = makeVertex(points[size_t(v)], corners[3 * t + k], color);
            vertex.color[3] = detail;
            if (!layer && !detail) continue;
            const auto corner = size_t(std::find(polygon.begin(), polygon.end(), v) - polygon.begin());
            const Vec2& uv = uvs[size_t(g.primStarts()[prim]) + corner];
            vertex.normal[3] = layer;
            vertex.uv[0] = uv.x();
            vertex.uv[1] = uv.y();
        }
    });

    // Aristas de los polígonos. En una malla fracturada se omiten las que solo
    // separan trozos de una misma cara plana.
    struct Edge {
        int32_t a, b, prim;
        bool operator<(const Edge& o) const { return a != o.a ? a < o.a : b != o.b ? b < o.b : prim < o.prim; }
    };
    const auto normalOf = [&](int32_t index) {
        const auto prim = g.prim(size_t(index));
        const Vec3d a = points[size_t(prim[0])].cast<double>();
        Vec3d n = Vec3d::Zero();
        for (size_t k = 1; k + 1 < prim.size(); ++k)
            n += (points[size_t(prim[k])].cast<double>() - a).cross(points[size_t(prim[k + 1])].cast<double>() - a);
        return Vec3d(n.normalized());
    };
    std::vector<Edge> edges;
    edges.reserve(g.vertexCount());
    for (size_t i = 0; i < g.primCount(); ++i) {
        const auto prim = g.prim(i);
        for (size_t k = 0; k < prim.size(); ++k) {
            const int32_t a = prim[k], b = prim[(k + 1) % prim.size()];
            if (a != b) edges.push_back({std::min(a, b), std::max(a, b), int32_t(i)});
        }
    }
    std::sort(edges.begin(), edges.end());
    const Color lineColor{14, 15, 18, 150};
    for (size_t i = 0, j = 0; i < edges.size(); i = j) {
        for (j = i; j < edges.size() && edges[j].a == edges[i].a && edges[j].b == edges[i].b;) ++j;
        if (insides && j - i == 2 && normalOf(edges[i].prim).dot(normalOf(edges[i + 1].prim)) > 0.99999)
            continue;
        for (int32_t v : {edges[i].a, edges[i].b})
            out.lines.push_back(makeVertex(points[size_t(v)], Vec3::Zero(), lineColor));
    }

    std::vector<int32_t> loose;
    std::vector<uint8_t> used(points.size(), 0);
    for (int32_t v : g.vertices()) used[size_t(v)] = 1;
    for (size_t i = 0; i < points.size(); ++i)
        if (!used[i]) loose.push_back(int32_t(i));
    const auto* sizes = g.points.find<float>(attr::size);
    out.points.resize(loose.size());
    tbb::parallel_for(size_t(0), loose.size(), [&](size_t k) {
        const auto i = size_t(loose[k]);
        out.points[k] = makeVertex(points[i], Vec3::Zero(), shown(materials.point(i)));
        if (sizes) std::memcpy(out.points[k].normal, &(*sizes)[i], sizeof(float));
    });
    return out;
}

}  // namespace ff
