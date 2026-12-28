// USD en texto (.usda): lo abren Blender, Houdini, Maya, Unreal y Omniverse.
#include "formats/formats.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>

namespace ff::formats {
namespace {

class Text {
public:
    std::string out;

    Text& raw(std::string_view s) {
        out += s;
        return *this;
    }
    Text& number(float v) {
        char buffer[32];
        const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, std::isfinite(v) ? v : 0.f);
        out.append(buffer, end);
        return *this;
    }
    Text& number(int32_t v) { return raw(std::to_string(v)); }
    template <class V>
    Text& tuple(const V& v) {
        out += '(';
        for (Eigen::Index k = 0; k < v.size(); ++k) {
            if (k) out += ", ";
            number(v[k]);
        }
        out += ')';
        return *this;
    }
    /// `name = [a, b, c]`, con un elemento por llamada a `each(i)`.
    template <class F>
    Text& list(std::string_view name, size_t count, F&& each) {
        raw(name).raw(" = [");
        for (size_t i = 0; i < count; ++i) {
            if (i) out += ", ";
            each(i);
        }
        return raw("]");
    }
};

/// Una ruta va entre arrobas, y tres si contiene alguna.
std::string asset(const std::filesystem::path& file) {
    const std::string name = toUtf8(file);
    const char* mark = name.find('@') == std::string::npos ? "@" : "@@@";
    return mark + name + mark;
}

void writeMaterial(Text& t, const Material& m, size_t number, ImageFiles& files) {
    const std::string name = "material_" + std::to_string(number + 1), path = "/objeto/" + name;
    const Vec3 color = toLinear(m.color);
    t.raw("    def Material \"" + name + "\"\n    {\n        token outputs:surface.connect = <" + path + "/superficie.outputs:surface>\n\n"
          "        def Shader \"superficie\"\n        {\n            uniform token info:id = \"UsdPreviewSurface\"\n");
    if (m.texture) t.raw("            color3f inputs:diffuseColor.connect = <" + path + "/color.outputs:rgb>\n");
    else t.raw("            color3f inputs:diffuseColor = ").tuple(color).raw("\n");
    if (m.roughTexture) t.raw("            float inputs:roughness.connect = <" + path + "/rugosidad.outputs:g>\n");
    else t.raw("            float inputs:roughness = ").number(m.roughness).raw("\n");
    t.raw("            float inputs:metallic = ").number(m.metal).raw("\n");
    if (m.normalTexture) t.raw("            normal3f inputs:normal.connect = <" + path + "/normales.outputs:rgb>\n");
    if (m.emission > 0) t.raw("            color3f inputs:emissiveColor = ").tuple(Vec3(color * m.emission)).raw("\n");
    if (m.glass > 0) t.raw("            float inputs:opacity = ").number(1 - m.glass).raw("\n            float inputs:ior = 1.5\n");
    t.raw("            token outputs:surface\n        }\n");
    const auto image = [&](const char* shader, int32_t id, const char* space, const char* output, const Eigen::Vector4f& scale, const Eigen::Vector4f& bias) {
        if (!id) return;
        t.raw(std::string("\n        def Shader \"") + shader + "\"\n        {\n            uniform token info:id = \"UsdUVTexture\"\n            asset inputs:file = " + asset(files.of(id)) +
              "\n            float2 inputs:st.connect = <" + path + "/coordenadas.outputs:result>\n            token inputs:wrapS = \"repeat\"\n            token inputs:wrapT = \"repeat\"\n"
              "            token inputs:sourceColorSpace = \"" + space + "\"\n            float4 inputs:scale = ");
        t.tuple(scale).raw("\n            float4 inputs:bias = ").tuple(bias).raw(std::string("\n            ") + output + "\n        }\n");
    };
    const Eigen::Vector4f none = Eigen::Vector4f::Zero();
    image("color", m.texture, "sRGB", "float3 outputs:rgb", {color.x(), color.y(), color.z(), 1}, none);
    image("rugosidad", m.roughTexture, "raw", "float outputs:g", Eigen::Vector4f::Constant(m.roughness), none);
    const float k = m.normalAmount;
    image("normales", m.normalTexture, "raw", "float3 outputs:rgb", {2 * k, 2 * k, 2, 1}, {-k, -k, -1, 0});
    if (m.usesImages())
        t.raw("\n        def Shader \"coordenadas\"\n        {\n            uniform token info:id = \"UsdPrimvarReader_float2\"\n"
              "            string inputs:varname = \"st\"\n            float2 outputs:result\n        }\n");
    t.raw("    }\n\n");
}

}  // namespace

void writeUsd(const Geometry& g, const std::filesystem::path& path) {
    if (g.pointCount() == 0) throw CookError("No hay nada que guardar");
    const Palette palette = paletteOf(g);
    const auto& points = g.positions();
    Text t;
    t.raw("#usda 1.0\n(\n    defaultPrim = \"objeto\"\n    metersPerUnit = 1\n    upAxis = \"Y\"\n)\n\ndef Xform \"objeto\"\n{\n");
    ImageFiles files(path);
    for (size_t i = 0; i < palette.materials.size(); ++i) writeMaterial(t, palette.materials[i], i, files);
    const auto bounds = [&](const Bounds& b) { t.raw("        float3[] extent = [").tuple(b.min).raw(", ").tuple(b.max).raw("]\n"); };

    if (g.primCount() > 0) {
        const bool mapped = std::any_of(palette.materials.begin(), palette.materials.end(), [](const Material& m) { return m.usesImages(); });
        // Un objeto por pieza, como en OBJ y GLB.
        const auto* piece = g.prims.find<int32_t>(attr::piece);
        std::map<int32_t, std::vector<size_t>> groups;
        for (size_t f = 0; f < g.primCount(); ++f) groups[piece ? (*piece)[f] : -1].push_back(f);
        const TriMesh mesh = triangulate(g);
        const std::vector<Vec3> corners = cornerNormals(g, mesh);
        std::vector<Vec3> normals(g.vertexCount(), Vec3::UnitY());
        for (size_t c = 0; c < mesh.tris.size() * 3; ++c) {
            const auto f = size_t(mesh.sourcePrim[c / 3]);
            const auto prim = g.prim(f);
            const auto at = std::find(prim.begin(), prim.end(), mesh.tris[c / 3][c % 3]) - prim.begin();
            if (corners[c].allFinite()) normals[size_t(g.primStarts()[f]) + size_t(at)] = corners[c];
        }
        const std::vector<Vec2> uvs = mapped ? cornerUvs(g) : std::vector<Vec2>();
        std::vector<int32_t> local(points.size(), -1);
        for (const auto& [number, faces] : groups) {
            std::vector<int32_t> used, index;
            std::vector<size_t> corner;
            Bounds box;
            std::map<int32_t, std::vector<int32_t>> parts;
            for (size_t k = 0; k < faces.size(); ++k) {
                parts[palette.ofPrim[faces[k]]].push_back(int32_t(k));
                auto c = size_t(g.primStarts()[faces[k]]);
                for (int32_t v : g.prim(faces[k])) {
                    if (local[size_t(v)] < 0) {
                        local[size_t(v)] = int32_t(used.size());
                        used.push_back(v);
                        box.expand(points[size_t(v)]);
                    }
                    index.push_back(local[size_t(v)]);
                    corner.push_back(c++);
                }
            }
            for (int32_t v : used) local[size_t(v)] = -1;
            const std::string name = number < 0 ? "malla" : "pieza_" + std::to_string(number);
            const auto binding = [](int32_t m) { return "rel material:binding = </objeto/material_" + std::to_string(m + 1) + ">\n"; };
            t.raw("    def Mesh \"" + name + "\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n        uniform token subdivisionScheme = \"none\"\n        uniform bool doubleSided = 1\n");
            bounds(box);
            t.raw("        ").list("point3f[] points", used.size(), [&](size_t i) { t.tuple(points[size_t(used[i])]); }).raw("\n");
            t.raw("        ").list("int[] faceVertexCounts", faces.size(), [&](size_t i) { t.number(int32_t(g.prim(faces[i]).size())); }).raw("\n");
            t.raw("        ").list("int[] faceVertexIndices", index.size(), [&](size_t i) { t.number(index[i]); }).raw("\n");
            t.raw("        ").list("normal3f[] normals", corner.size(), [&](size_t i) { t.tuple(normals[corner[i]]); }).raw(" (\n            interpolation = \"faceVarying\"\n        )\n");
            if (mapped) t.raw("        ").list("texCoord2f[] primvars:st", corner.size(), [&](size_t i) { t.tuple(uvs[corner[i]]); }).raw(" (\n            interpolation = \"faceVarying\"\n        )\n");
            // Color liso para los programas que no miran los materiales.
            t.raw("        ").list("color3f[] primvars:displayColor", parts.size() == 1 ? 1 : faces.size(), [&](size_t i) {
                t.tuple(toLinear(palette.materials[size_t(palette.ofPrim[faces[i]])].color));
            }).raw(std::string(" (\n            interpolation = \"") + (parts.size() == 1 ? "constant" : "uniform") + "\"\n        )\n");
            t.raw("        " + binding(parts.begin()->first));
            if (parts.size() > 1) {
                t.raw("        uniform token subsetFamily:materialBind:familyType = \"partition\"\n");
                for (const auto& [m, list] : parts) {
                    t.raw("\n        def GeomSubset \"parte_" + std::to_string(m + 1) + "\" (\n            prepend apiSchemas = [\"MaterialBindingAPI\"]\n        )\n        {\n"
                          "            uniform token elementType = \"face\"\n            uniform token familyName = \"materialBind\"\n            ");
                    t.list("int[] indices", list.size(), [&](size_t i) { t.number(list[i]); }).raw("\n            " + binding(m) + "        }\n");
                }
            }
            t.raw("    }\n\n");
        }
    }

    std::vector<uint8_t> inFace(points.size(), 0);
    for (int32_t v : g.vertices()) inFace[size_t(v)] = 1;
    std::vector<size_t> loose;
    Bounds box;
    for (size_t i = 0; i < points.size(); ++i)
        if (!inFace[i]) {
            loose.push_back(i);
            box.expand(points[i]);
        }
    if (!loose.empty()) {
        const auto* size = g.points.find<float>(attr::size);
        const Materials look(g);
        t.raw("    def Points \"puntos\"\n    {\n");
        bounds(box);
        t.raw("        ").list("point3f[] points", loose.size(), [&](size_t i) { t.tuple(points[loose[i]]); }).raw("\n");
        t.raw("        ").list("float[] widths", loose.size(), [&](size_t i) { t.number(size ? (*size)[loose[i]] : 0.01f); }).raw("\n");
        t.raw("        ").list("color3f[] primvars:displayColor", loose.size(), [&](size_t i) { t.tuple(toLinear(look.point(loose[i]).color)); })
            .raw(" (\n            interpolation = \"vertex\"\n        )\n    }\n");
    }
    t.raw("}\n");
    writeFileSafely(path, t.out);
}

}  // namespace ff::formats
