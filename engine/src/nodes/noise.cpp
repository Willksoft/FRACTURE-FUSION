#include "ff/mesh_ops.h"
#include "nodes/nodes.h"
#include "noise.h"
#include "parallel.h"

namespace ff::nodes {
namespace {

Geometry displace(CookContext& c) {
    Geometry g = c.input(0);
    const double amplitude = c.getFloat("amplitude"), frequency = c.getFloat("frequency");
    const int octaves = c.getInt("octaves");
    const auto seed = uint64_t(c.getInt("seed"));
    const Vec3d offset = c.getVec3("offset").cast<double>();
    const bool alongNormal = c.getString("direction") == "normal";
    if (amplitude == 0) return g;
    if (alongNormal && g.primCount() == 0)
        throw CookError("Los puntos sueltos no tienen normal. Usa la dirección «Cualquiera»");

    const auto normals = alongNormal ? pointNormals(g) : std::vector<Vec3>{};
    const std::vector<float> mask = maskOf(c, g);
    auto& points = g.editPositions();
    parallelFor(points.size(), 2048, [&](size_t i) {
        if (i % 2048 == 0) c.checkCancelled();
        const Vec3d p = points[i].cast<double>(), at = p * frequency + offset;
        Vec3d push;
        if (alongNormal)
            push = normals[i].cast<double>() * fractalNoise(at, octaves, seed);
        else
            for (int k = 0; k < 3; ++k) push[k] = fractalNoise(at, octaves, seed * 3 + uint64_t(k) + 1);
        points[i] = (p + (mask.empty() ? amplitude : amplitude * double(mask[i])) * push).cast<float>();
    });
    return g;
}

}  // namespace

void registerNoise(Registry& registry) {
    registry.add({.id = "noise", .label = "Ruido", .category = category::modify,
                  .description = "Deforma la superficie con irregularidades.", .inputs = {{"Geometría"}},
                  .params = {ParamSpec::real("amplitude", "Amplitud", 0.2, 0, 2),
                             ParamSpec::real("frequency", "Frecuencia", 1.5, 0.1, 10).limits(0, 1e4),
                             ParamSpec::integer("octaves", "Detalle", 4, 1, 8).limits(1, 12),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9),
                             ParamSpec::choice("direction", "Dirección",
                                               {{"normal", "Hacia fuera"}, {"any", "Cualquiera"}}),
                             ParamSpec::vector("offset", "Desplazar ruido", Vec3(0, 0, 0), -10, 10), maskedParam()},
                  .cook = displace, .externalKey = {}});
}

}  // namespace ff::nodes
