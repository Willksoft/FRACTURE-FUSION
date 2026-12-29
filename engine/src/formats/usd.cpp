// USD en texto (.usda): lo abren Blender, Houdini, Maya, Unreal y Omniverse.
#include "formats/formats.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"
#include "hash.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>
#include <utility>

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
    /// `[a, b, c]`, con un elemento por llamada a `each(texto, i)`.
    template <class F>
    Text& list(size_t count, F&& each) {
        raw("[");
        for (size_t i = 0; i < count; ++i) {
            if (i) out += ", ";
            each(*this, i);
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

/// Un valor a lo largo de la animación, ya escrito. Los textos esperan en un
/// archivo aparte, porque USD los quiere agrupados por valor y no por fotograma.
struct Track {
    struct Sample {
        int frame;
        uint64_t offset, size, hash;
    };
    std::vector<Sample> samples;
    int last = 0;  ///< Último fotograma en el que se ha dado un valor.
    bool sampled() const { return samples.size() > 1; }
};

struct Attribute {
    const char* type;
    std::string name;
    const char* extra = nullptr;  ///< Interpolación, si la lleva.
};

struct Slot {
    Material look;
    Track color, rough, metal, normalScale, normalBias, light, opacity;
    bool used = false, shines = false, clear = false;
};

struct Body {
    Track visible, extent, points, counts, index, normals, uvs, plain, colors, widths;
    std::map<size_t, Track> parts;  ///< Caras de cada material.
    int first = 0;
    bool present = false, mapped = false;
};

bool same(const Material& a, const Material& b) {
    return a.color == b.color && a.roughness == b.roughness && a.metal == b.metal && a.emission == b.emission && a.glass == b.glass &&
           a.texture == b.texture && a.roughTexture == b.roughTexture && a.normalTexture == b.normalTexture && a.normalAmount == b.normalAmount;
}
bool sameImages(const Material& a, const Material& b) {
    return a.texture == b.texture && a.roughTexture == b.roughTexture && a.normalTexture == b.normalTexture;
}

}  // namespace

struct UsdWriter::Parts {
    Parts(std::filesystem::path file, int from, int to, int rate)
        : path(std::move(file)), first(from), last(to), fps(rate), store(sideFile(path)), images(path) {}

    std::filesystem::path path;
    int first, last, fps;
    FileWriter store;
    ImageFiles images;
    std::vector<Slot> slots;
    std::map<int32_t, Body> meshes;
    Body cloud;
    bool any = false;

    static std::filesystem::path sideFile(std::filesystem::path p) {
        p += ".valores";
        return p;
    }

    /// `steps`: el valor salta de uno a otro, sin pasos intermedios.
    void set(Track& track, int frame, const std::string& text, bool steps = false) {
        Hasher h;
        h.add(text);
        const bool repeated = !track.samples.empty() && track.samples.back().hash == h.value() && track.samples.back().size == text.size();
        if (!repeated) {
            // Si llevaba un rato quieto, se quedaría a medio camino entre los dos valores.
            if (!steps && !track.samples.empty() && track.samples.back().frame < track.last) {
                track.samples.push_back(track.samples.back());
                track.samples.back().frame = track.last;
            }
            track.samples.push_back({frame, store.size(), text.size(), h.value()});
            store.write(text);
        }
        track.last = frame;
    }

    void addMaterials(const Palette& palette, int frame, std::vector<size_t>& slotOf) {
        for (Slot& s : slots) s.used = false;
        slotOf.assign(palette.materials.size(), size_t(-1));
        // Cada material sigue en su sitio aunque cambie de color; si no hay uno igual, ocupa uno libre con las mismas imágenes.
        for (const bool exact : {true, false})
            for (size_t m = 0; m < palette.materials.size(); ++m)
                for (size_t k = 0; slotOf[m] == size_t(-1) && k < slots.size(); ++k)
                    if (!slots[k].used && (exact ? same : sameImages)(slots[k].look, palette.materials[m])) slotOf[m] = k, slots[k].used = true;
        for (size_t m = 0; m < palette.materials.size(); ++m) {
            if (slotOf[m] == size_t(-1)) {
                slotOf[m] = slots.size();
                slots.emplace_back().used = true;
            }
            Slot& s = slots[slotOf[m]];
            const Material& a = s.look = palette.materials[m];
            const Vec3 color = toLinear(a.color);
            const float k = a.normalAmount;
            using V4 = Eigen::Vector4f;
            const auto one = [](float v) { return Text().number(v).out; };
            const auto many = [](const auto& v) { return Text().tuple(v).out; };
            set(s.color, frame, a.texture ? many(V4(color.x(), color.y(), color.z(), 1)) : many(color));
            set(s.rough, frame, a.roughTexture ? many(V4(V4::Constant(a.roughness))) : one(a.roughness));
            set(s.metal, frame, one(a.metal));
            set(s.normalScale, frame, many(V4(2 * k, 2 * k, 2, 1)));
            set(s.normalBias, frame, many(V4(-k, -k, -1, 0)));
            set(s.light, frame, many(Vec3(color * a.emission)));
            set(s.opacity, frame, one(1 - a.glass));
            s.shines |= a.emission > 0;
            s.clear |= a.glass > 0;
        }
    }

    void show(Body& body, int frame) {
        if (body.first == 0) {
            body.first = frame;
            if (frame > first) set(body.visible, first, "\"invisible\"", true);
        }
        set(body.visible, frame, "\"inherited\"", true);
        body.present = true;
    }

    void setBounds(Body& body, int frame, const Bounds& b) { set(body.extent, frame, "[" + Text().tuple(b.min).raw(", ").tuple(b.max).out + "]"); }

    void addMeshes(const Geometry& g, int frame) {
        const auto& points = g.positions();
        const Palette palette = paletteOf(g);
        std::vector<size_t> slotOf;
        addMaterials(palette, frame, slotOf);
        const bool mapped = std::any_of(palette.materials.begin(), palette.materials.end(), [](const Material& m) { return m.usesImages(); });
        // Un objeto por pieza, como en OBJ y GLB.
        const auto* piece = g.prims.find<int32_t>(attr::piece);
        std::map<int32_t, std::vector<size_t>> groups;
        for (size_t f = 0; f < g.primCount(); ++f) groups[piece ? std::max((*piece)[f], -1) : -1].push_back(f);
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
        const auto list = [](size_t count, auto&& each) { return Text().list(count, each).out; };
        for (const auto& [number, faces] : groups) {
            Body& body = meshes[number];
            show(body, frame);
            std::vector<int32_t> used, index;
            std::vector<size_t> corner;
            Bounds box;
            std::map<size_t, std::vector<int32_t>> parts;
            for (size_t k = 0; k < faces.size(); ++k) {
                parts[slotOf[size_t(palette.ofPrim[faces[k]])]].push_back(int32_t(k));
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
            setBounds(body, frame, box);
            set(body.points, frame, list(used.size(), [&](Text& t, size_t i) { t.tuple(points[size_t(used[i])]); }));
            set(body.counts, frame, list(faces.size(), [&](Text& t, size_t i) { t.number(int32_t(g.prim(faces[i]).size())); }), true);
            set(body.index, frame, list(index.size(), [&](Text& t, size_t i) { t.number(index[i]); }), true);
            set(body.normals, frame, list(corner.size(), [&](Text& t, size_t i) { t.tuple(normals[corner[i]]); }));
            if (mapped) set(body.uvs, frame, list(corner.size(), [&](Text& t, size_t i) { t.tuple(uvs[corner[i]]); }));
            body.mapped |= mapped;
            // Color liso para los programas que no miran los materiales.
            const auto color = [&](size_t f) { return toLinear(palette.materials[size_t(palette.ofPrim[faces[f]])].color); };
            set(body.plain, frame, "[" + Text().tuple(color(0)).out + "]");
            if (first < last || parts.size() > 1) set(body.colors, frame, list(faces.size(), [&](Text& t, size_t i) { t.tuple(color(i)); }));
            for (const auto& [slot, own] : parts)
                if (Track& t = body.parts[slot]; t.samples.empty() && frame > body.first) set(t, body.first, "[]", true);
            for (auto& [slot, track] : body.parts) {
                const auto own = parts.find(slot);
                set(track, frame, own == parts.end() ? "[]" : list(own->second.size(), [&](Text& t, size_t i) { t.number(own->second[i]); }), true);
            }
        }
    }

    void addCloud(const Geometry& g, int frame) {
        const auto& points = g.positions();
        std::vector<uint8_t> inFace(points.size(), 0);
        for (int32_t v : g.vertices()) inFace[size_t(v)] = 1;
        std::vector<size_t> loose;
        Bounds box;
        for (size_t i = 0; i < points.size(); ++i)
            if (!inFace[i]) {
                loose.push_back(i);
                box.expand(points[i]);
            }
        if (loose.empty()) return;
        const auto* size = g.points.find<float>(attr::size);
        const Materials look(g);
        const auto list = [&](auto&& each) { return Text().list(loose.size(), [&](Text& t, size_t i) { each(t, loose[i]); }).out; };
        show(cloud, frame);
        setBounds(cloud, frame, box);
        set(cloud.points, frame, list([&](Text& t, size_t i) { t.tuple(points[i]); }));
        set(cloud.widths, frame, list([&](Text& t, size_t i) { t.number(size ? (*size)[i] : 0.01f); }));
        set(cloud.colors, frame, list([&](Text& t, size_t i) { t.tuple(toLinear(look.point(i).color)); }));
    }

    // --- Archivo final

    /// Copia un valor guardado aparte.
    void copy(FileWriter& out, std::ifstream& in, const Track::Sample& s) {
        in.seekg(std::streamoff(s.offset));
        std::string block;
        for (uint64_t left = s.size; left > 0; left -= block.size()) {
            block.resize(size_t(std::min<uint64_t>(left, 1 << 20)));
            if (!in.read(block.data(), std::streamsize(block.size()))) throw std::runtime_error("No se puede leer el archivo temporal de la animación");
            out.write(block);
        }
    }

    void write(FileWriter& out, std::ifstream& in, const std::string& margin, const Attribute& a, const Track& track) {
        if (track.samples.empty()) return;
        const std::string start = margin + a.type + " " + a.name, extra = a.extra ? std::string(" (\n") + margin + "    interpolation = \"" + a.extra + "\"\n" + margin + ")" : "";
        if (!track.sampled()) {
            out.write(start + " = ");
            copy(out, in, track.samples[0]);
            out.write(extra + "\n");
            return;
        }
        if (a.extra) out.write(start + extra + "\n");
        out.write(start + ".timeSamples = {\n");
        for (const auto& s : track.samples) {
            out.write(margin + "    " + std::to_string(s.frame) + ": ");
            copy(out, in, s);
            out.write(",\n");
        }
        out.write(margin + "}\n");
    }

    void writeMaterial(FileWriter& out, std::ifstream& in, const Slot& s, size_t number) {
        const Material& m = s.look;
        const std::string name = "material_" + std::to_string(number + 1), path = "/objeto/" + name, margin(12, ' ');
        const auto value = [&](const char* type, const char* input, const Track& t) { write(out, in, margin, {type, std::string("inputs:") + input}, t); };
        const auto link = [&](const char* type, const char* input, const char* from) {
            out.write(margin + type + " inputs:" + input + ".connect = <" + path + "/" + from + ">\n");
        };
        out.write("    def Material \"" + name + "\"\n    {\n        token outputs:surface.connect = <" + path + "/superficie.outputs:surface>\n\n"
                  "        def Shader \"superficie\"\n        {\n            uniform token info:id = \"UsdPreviewSurface\"\n");
        if (m.texture) link("color3f", "diffuseColor", "color.outputs:rgb");
        else value("color3f", "diffuseColor", s.color);
        if (m.roughTexture) link("float", "roughness", "rugosidad.outputs:g");
        else value("float", "roughness", s.rough);
        value("float", "metallic", s.metal);
        if (m.normalTexture) link("normal3f", "normal", "normales.outputs:rgb");
        if (s.shines) value("color3f", "emissiveColor", s.light);
        if (s.clear) {
            value("float", "opacity", s.opacity);
            out.write(margin + "float inputs:ior = 1.5\n");
        }
        out.write(margin + "token outputs:surface\n        }\n");
        const auto image = [&](const char* shader, int32_t id, const char* space, const char* output, const Track* scale, const Track* bias) {
            if (!id) return;
            out.write(std::string("\n        def Shader \"") + shader + "\"\n        {\n            uniform token info:id = \"UsdUVTexture\"\n            asset inputs:file = " + asset(images.of(id)) +
                      "\n            float2 inputs:st.connect = <" + path + "/coordenadas.outputs:result>\n            token inputs:wrapS = \"repeat\"\n            token inputs:wrapT = \"repeat\"\n"
                      "            token inputs:sourceColorSpace = \"" + space + "\"\n");
            value("float4", "scale", *scale);
            if (bias) value("float4", "bias", *bias);
            else out.write(margin + "float4 inputs:bias = (0, 0, 0, 0)\n");
            out.write(margin + output + "\n        }\n");
        };
        image("color", m.texture, "sRGB", "float3 outputs:rgb", &s.color, nullptr);
        image("rugosidad", m.roughTexture, "raw", "float outputs:g", &s.rough, nullptr);
        image("normales", m.normalTexture, "raw", "float3 outputs:rgb", &s.normalScale, &s.normalBias);
        if (m.usesImages())
            out.write("\n        def Shader \"coordenadas\"\n        {\n            uniform token info:id = \"UsdPrimvarReader_float2\"\n"
                      "            string inputs:varname = \"st\"\n            float2 outputs:result\n        }\n");
        out.write("    }\n\n");
    }

    void writeMesh(FileWriter& out, std::ifstream& in, int32_t number, const Body& b) {
        const std::string name = number < 0 ? "malla" : "pieza_" + std::to_string(number), margin(8, ' ');
        const auto binding = [](size_t m) { return "rel material:binding = </objeto/material_" + std::to_string(m + 1) + ">\n"; };
        const bool many = b.parts.size() > 1;
        out.write("    def Mesh \"" + name + "\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n        uniform token subdivisionScheme = \"none\"\n        uniform bool doubleSided = 1\n");
        const auto value = [&](Attribute a, const Track& t) { write(out, in, margin, a, t); };
        if (b.visible.sampled()) value({"token", "visibility"}, b.visible);
        value({"float3[]", "extent"}, b.extent);
        value({"point3f[]", "points"}, b.points);
        value({"int[]", "faceVertexCounts"}, b.counts);
        value({"int[]", "faceVertexIndices"}, b.index);
        value({"normal3f[]", "normals", "faceVarying"}, b.normals);
        if (b.mapped) value({"texCoord2f[]", "primvars:st", "faceVarying"}, b.uvs);
        value({"color3f[]", "primvars:displayColor", many ? "uniform" : "constant"}, many ? b.colors : b.plain);
        out.write(margin + binding(b.parts.begin()->first));
        if (many) {
            out.write(margin + "uniform token subsetFamily:materialBind:familyType = \"partition\"\n");
            for (const auto& [m, track] : b.parts) {
                out.write("\n        def GeomSubset \"parte_" + std::to_string(m + 1) + "\" (\n            prepend apiSchemas = [\"MaterialBindingAPI\"]\n        )\n        {\n"
                          "            uniform token elementType = \"face\"\n            uniform token familyName = \"materialBind\"\n");
                write(out, in, std::string(12, ' '), {"int[]", "indices"}, track);
                out.write("            " + binding(m) + "        }\n");
            }
        }
        out.write("    }\n\n");
    }
};

UsdWriter::UsdWriter(std::filesystem::path path, int first, int last, int fps) : parts_(new Parts(std::move(path), first, last, fps)) {}
UsdWriter::~UsdWriter() = default;

void UsdWriter::add(const Geometry& g, int frame) {
    Parts& p = *parts_;
    for (auto& [number, body] : p.meshes) body.present = false;
    p.cloud.present = false;
    if (g.primCount() > 0) p.addMeshes(g, frame);
    p.addCloud(g, frame);
    for (auto& [number, body] : p.meshes)
        if (!body.present) p.set(body.visible, frame, "\"invisible\"", true);
    if (p.cloud.first && !p.cloud.present) p.set(p.cloud.visible, frame, "\"invisible\"", true);
    p.any |= g.pointCount() > 0;
}

void UsdWriter::finish() {
    Parts& p = *parts_;
    if (!p.any) throw CookError("No hay nada que guardar");
    std::ifstream in(p.store.flushed(), std::ios::binary);
    FileWriter out(p.path);
    out.write("#usda 1.0\n(\n    defaultPrim = \"objeto\"\n");
    if (p.last > p.first) {
        const std::string fps = std::to_string(p.fps);
        out.write("    endTimeCode = " + std::to_string(p.last) + "\n    framesPerSecond = " + fps + "\n    metersPerUnit = 1\n    startTimeCode = " + std::to_string(p.first) +
                  "\n    timeCodesPerSecond = " + fps + "\n");
    } else out.write("    metersPerUnit = 1\n");
    out.write("    upAxis = \"Y\"\n)\n\ndef Xform \"objeto\"\n{\n");
    for (size_t i = 0; i < p.slots.size(); ++i) p.writeMaterial(out, in, p.slots[i], i);
    for (const auto& [number, body] : p.meshes) p.writeMesh(out, in, number, body);
    if (p.cloud.first) {
        const Body& b = p.cloud;
        const std::string margin(8, ' ');
        out.write("    def Points \"puntos\"\n    {\n");
        if (b.visible.sampled()) p.write(out, in, margin, {"token", "visibility"}, b.visible);
        p.write(out, in, margin, {"float3[]", "extent"}, b.extent);
        p.write(out, in, margin, {"point3f[]", "points"}, b.points);
        p.write(out, in, margin, {"float[]", "widths"}, b.widths);
        p.write(out, in, margin, {"color3f[]", "primvars:displayColor", "vertex"}, b.colors);
        out.write("    }\n");
    }
    out.write("}\n");
    out.commit();
}

}  // namespace ff::formats
