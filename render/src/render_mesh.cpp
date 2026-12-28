#include "ff/render/render_mesh.h"

#include "ff/mesh_ops.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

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

/// La proporción áurea reparte los tonos sin que se repitan colores vecinos.
double spread(int32_t piece) { return std::fmod(piece * 0.6180339887498949 + 0.05, 1.0); }

Color primColor(ColorMode mode, int32_t piece, bool inside) {
    if (mode == ColorMode::Pieces) return hsv(spread(piece), inside ? 0.75 : 0.5, inside ? 0.7 : 0.92);
    // Una variación leve de brillo ayuda a distinguir piezas contiguas.
    const double shade = piece < 0 ? 1.0 : 0.94 + 0.12 * spread(piece);
    return inside ? rgb(0.93 * shade, 0.46 * shade, 0.16 * shade) : rgb(0.66 * shade, 0.68 * shade, 0.72 * shade);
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
    const auto isInside = [&](size_t prim) { return insides && (*insides)[prim] != 0; };

    // Normal de cada cara, con longitud proporcional a su área.
    std::vector<Vec3> weighted(g.primCount()), normals(g.primCount());
    tbb::parallel_for(size_t(0), g.primCount(), [&](size_t i) {
        const auto prim = g.prim(i);
        Vec3d n = Vec3d::Zero();
        for (size_t k = 1; k + 1 < prim.size(); ++k) {
            const Vec3d a = points[size_t(prim[0])].cast<double>();
            n += (points[size_t(prim[k])].cast<double>() - a).cross(points[size_t(prim[k + 1])].cast<double>() - a);
        }
        const double length = n.norm();
        weighted[i] = n.cast<float>();
        normals[i] = length > 0 ? Vec3((n / length).cast<float>()) : Vec3(0, 1, 0);
    });

    // Caras que tocan cada punto, en una lista compacta.
    std::vector<int32_t> firstPrim(points.size() + 1, 0), primsOf(g.vertexCount());
    for (int32_t v : g.vertices()) ++firstPrim[size_t(v) + 1];
    for (size_t i = 1; i < firstPrim.size(); ++i) firstPrim[i] += firstPrim[i - 1];
    {
        std::vector<int32_t> next(firstPrim.begin(), firstPrim.end() - 1);
        for (size_t i = 0; i < g.primCount(); ++i)
            for (int32_t v : g.prim(i)) primsOf[size_t(next[size_t(v)]++)] = int32_t(i);
    }

    const float smoothest = std::cos(options.smoothAngle * float(kPi) / 180);
    const auto cornerNormal = [&](size_t prim, int32_t point) {
        if (isInside(prim)) return normals[prim];  // los cortes son planos
        Vec3 sum = Vec3::Zero();
        for (int32_t k = firstPrim[size_t(point)]; k < firstPrim[size_t(point) + 1]; ++k) {
            const auto other = size_t(primsOf[size_t(k)]);
            if (!isInside(other) && normals[other].dot(normals[prim]) >= smoothest) sum += weighted[other];
        }
        const float length = sum.norm();
        return length > 0 ? Vec3(sum / length) : normals[prim];
    };

    const TriMesh mesh = triangulate(g);
    out.triangles.resize(mesh.tris.size() * 3);
    tbb::parallel_for(size_t(0), mesh.tris.size(), [&](size_t t) {
        const auto prim = size_t(mesh.sourcePrim[t]);
        const Color color = primColor(options.color, pieces ? (*pieces)[prim] : -1, isInside(prim));
        for (size_t k = 0; k < 3; ++k) {
            const int32_t v = mesh.tris[t][k];
            out.triangles[3 * t + k] = makeVertex(points[size_t(v)], cornerNormal(prim, v), color);
        }
    });

    // Aristas de los polígonos. En una malla fracturada se omiten las que solo
    // separan trozos de una misma cara plana.
    struct Edge {
        int32_t a, b, prim;
        bool operator<(const Edge& o) const { return a != o.a ? a < o.a : b != o.b ? b < o.b : prim < o.prim; }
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
        if (insides && j - i == 2 && normals[size_t(edges[i].prim)].dot(normals[size_t(edges[i + 1].prim)]) > 0.99999f)
            continue;
        for (int32_t v : {edges[i].a, edges[i].b})
            out.lines.push_back(makeVertex(points[size_t(v)], Vec3::Zero(), lineColor));
    }

    std::vector<int32_t> loose;
    for (size_t i = 0; i < points.size(); ++i) {
        if (firstPrim[i] == firstPrim[i + 1])
            loose.push_back(int32_t(i));
    }
    const auto* sizes = g.points.find<float>(attr::size);
    const auto* ages = g.points.find<float>(attr::age);
    const auto* colors = g.points.find<Vec3>(attr::color);
    out.points.resize(loose.size());
    tbb::parallel_for(size_t(0), loose.size(), [&](size_t k) {
        const auto i = size_t(loose[k]);
        Color color{255, 150, 64, 255};
        if (colors) color = rgb((*colors)[i].x(), (*colors)[i].y(), (*colors)[i].z());
        else if (ages) {  // las partículas nacen claras y se apagan
            const double t = (*ages)[i];
            color = rgb(0.95 - 0.40 * t, 0.80 - 0.36 * t, 0.62 - 0.20 * t);
        }
        out.points[k] = makeVertex(points[i], Vec3::Zero(), color);
        if (sizes) std::memcpy(out.points[k].normal, &(*sizes)[i], sizeof(float));
    });
    return out;
}

}  // namespace ff
