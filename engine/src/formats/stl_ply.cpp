// STL, la forma sin más que usan las impresoras 3D, y PLY, con colores.
#include "formats/formats.h"

#include "ff/image.h"
#include "ff/mesh_ops.h"

#include <bit>
#include <cmath>

static_assert(std::endian::native == std::endian::little, "Los formatos binarios se escriben tal como están en memoria");

namespace ff::formats {

Parts readStl(std::string_view bytes) {
    Parts out;
    const auto add = [&](const Vec3& p) {
        out.vertices.push_back(int32_t(out.positions.size()));
        out.positions.push_back(p);
    };
    uint32_t count = 0;
    if (bytes.size() >= 84) std::memcpy(&count, bytes.data() + 80, 4);
    // Algunos binarios también empiezan por «solid»: manda el tamaño.
    if (bytes.size() >= 84 && (bytes.size() == 84 + uint64_t(count) * 50 || !bytes.starts_with("solid"))) {
        ByteReader in(bytes.substr(84));
        if (uint64_t(count) * 50 > in.left()) throw CookError("El archivo STL está cortado");
        for (uint32_t t = 0; t < count; ++t) {
            in.take(12);
            for (int k = 0; k < 3; ++k) {
                const float x = in.read<float>(), y = in.read<float>(), z = in.read<float>();
                add({x, y, z});
            }
            in.take(2);
            out.closeFace();
        }
    } else {
        Words words(bytes);
        for (auto word = words.next(); !word.empty(); word = words.next()) {
            if (word == "vertex") {
                const float x = float(words.number()), y = float(words.number()), z = float(words.number());
                add({x, y, z});
            } else if (word == "endfacet" || word == "endloop") {
                if (out.vertices.size() > size_t(out.starts.back()) + 2) out.closeFace();
                else if (word == "endloop") throw CookError("Una cara del STL tiene menos de tres puntos");
            }
        }
        if (out.vertices.size() != size_t(out.starts.back())) throw CookError("El archivo STL está cortado");
    }
    if (out.positions.empty()) throw CookError("El archivo está vacío o no es un STL");
    return out;
}

std::string writeStl(const Geometry& g) {
    const TriMesh m = triangulate(g);
    if (m.tris.empty()) throw CookError("Un STL solo guarda caras, y aquí no hay ninguna");
    std::string out = "FRACTURE-FUSION";
    out.resize(80, ' ');
    put(out, uint32_t(m.tris.size()));
    const auto& p = g.positions();
    for (const Triangle& t : m.tris) {
        const Vec3 &a = p[size_t(t[0])], &b = p[size_t(t[1])], &c = p[size_t(t[2])];
        const Vec3 n = (b - a).cross(c - a).normalized();
        for (const Vec3& v : {n, a, b, c})
            for (int k = 0; k < 3; ++k) put(out, v[k]);
        put(out, uint16_t(0));
    }
    return out;
}

namespace {

enum class Number { I8, U8, I16, U16, I32, U32, F32, F64 };

Number numberType(std::string_view name) {
    constexpr std::pair<std::string_view, Number> kNames[] = {
        {"char", Number::I8}, {"int8", Number::I8}, {"uchar", Number::U8}, {"uint8", Number::U8}, {"short", Number::I16},
        {"int16", Number::I16}, {"ushort", Number::U16}, {"uint16", Number::U16}, {"int", Number::I32}, {"int32", Number::I32},
        {"uint", Number::U32}, {"uint32", Number::U32}, {"float", Number::F32}, {"float32", Number::F32}, {"double", Number::F64},
        {"float64", Number::F64}};
    for (const auto& [n, type] : kNames)
        if (n == name) return type;
    throw CookError("El PLY tiene un tipo de número desconocido: «" + std::string(name.substr(0, 40)) + "»");
}

struct Property {
    std::string name;
    Number type = Number::F32, countType = Number::U8;
    bool list = false;
};
struct Element {
    std::string name;
    uint64_t count = 0;
    std::vector<Property> properties;
};

}  // namespace

Parts readPly(std::string_view bytes) {
    if (!bytes.starts_with("ply")) throw CookError("El archivo no es un PLY");
    std::vector<Element> elements;
    std::string_view format;
    for (;;) {
        const size_t end = bytes.find('\n');
        if (end == std::string_view::npos) throw CookError("El archivo PLY está cortado");
        Words line(bytes.substr(0, end));
        bytes.remove_prefix(end + 1);
        const auto word = line.next();
        if (word == "end_header") break;
        if (word == "format") format = line.next();
        else if (word == "element") {
            Element e;
            e.name = line.next();
            const double count = line.number();
            if (!(count >= 0 && count < 2e9)) throw CookError("El archivo PLY está dañado");
            e.count = uint64_t(count);
            elements.push_back(std::move(e));
        } else if (word == "property" && !elements.empty()) {
            Property p;
            auto type = line.next();
            if (type == "list") {
                p.list = true;
                p.countType = numberType(line.next());
                type = line.next();
            }
            p.type = numberType(type);
            p.name = line.next();
            elements.back().properties.push_back(std::move(p));
        }
    }
    const bool text = format == "ascii";
    if (!text && format != "binary_little_endian" && format != "binary_big_endian") throw CookError("El archivo PLY está dañado");
    Words words(text ? bytes : std::string_view());
    ByteReader binary(text ? std::string_view() : bytes, format == "binary_big_endian");
    const auto read = [&](Number type) -> double {
        if (text) return words.number();
        switch (type) {
            case Number::I8: return binary.read<int8_t>();
            case Number::U8: return binary.read<uint8_t>();
            case Number::I16: return binary.read<int16_t>();
            case Number::U16: return binary.read<uint16_t>();
            case Number::I32: return binary.read<int32_t>();
            case Number::U32: return binary.read<uint32_t>();
            case Number::F32: return binary.read<float>();
            case Number::F64: return binary.read<double>();
        }
        return 0;
    };
    // Los enteros van de 0 a su máximo; los demás, de 0 a 1.
    const auto part = [](const Property& p, double v) { return float(p.type == Number::U8 ? v / 255 : p.type == Number::U16 ? v / 65535 : v); };
    const auto channel = [](const std::string& n) {
        return n == "red" || n == "r" || n == "diffuse_red" ? 0 : n == "green" || n == "g" || n == "diffuse_green" ? 1 : n == "blue" || n == "b" || n == "diffuse_blue" ? 2 : -1;
    };

    Parts out;
    std::vector<Vec2> pointUvs;
    for (const Element& e : elements) {
        const bool vertex = e.name == "vertex", face = e.name == "face";
        if (e.properties.empty()) continue;
        if (vertex && !out.positions.empty()) throw CookError("El archivo PLY está dañado: tiene dos listas de puntos");
        bool colors = false, uvs = false;
        for (const Property& p : e.properties) {
            colors |= channel(p.name) >= 0;
            uvs |= p.name == "s" || p.name == "u" || p.name == "texture_u";
        }
        for (uint64_t row = 0; row < e.count; ++row) {
            Vec3 position = Vec3::Zero(), color = Vec3::Zero();
            Vec2 uv = Vec2::Zero();
            const size_t first = out.vertices.size();
            for (const Property& p : e.properties) {
                if (p.list) {
                    const double count = read(p.countType);
                    if (!(count >= 0 && count < 1e8)) throw CookError("El archivo PLY está dañado");
                    const bool indices = face && (p.name == "vertex_indices" || p.name == "vertex_index");
                    for (double k = 0; k < count; ++k) {
                        const double v = read(p.type);
                        if (!indices) continue;
                        if (!(v >= 0 && v < 2147483647)) throw CookError("El archivo PLY está dañado: una cara usa un punto que no existe");
                        out.vertices.push_back(int32_t(v));
                    }
                    continue;
                }
                const double v = read(p.type);
                if (p.name == "x") position.x() = float(v);
                else if (p.name == "y") position.y() = float(v);
                else if (p.name == "z") position.z() = float(v);
                else if (p.name == "s" || p.name == "u" || p.name == "texture_u") uv.x() = float(v);
                else if (p.name == "t" || p.name == "v" || p.name == "texture_v") uv.y() = float(v);
                else if (const int c = channel(p.name); c >= 0) color[c] = std::clamp(part(p, v), 0.f, 1.f);
            }
            if (vertex) {
                out.positions.push_back(position);
                if (colors) out.pointColors.push_back(color);
                if (uvs) pointUvs.push_back(uv);
            } else if (face) {
                if (out.vertices.size() - first < 3) {
                    out.vertices.resize(first);  // una línea o un punto suelto
                    continue;
                }
                if (colors) {
                    // Casi siempre la cara siguiente es del mismo color.
                    if (out.materials.empty() || out.materials.back().color != color) out.materials.emplace_back().color = color;
                    out.closeFace(int32_t(out.materials.size()) - 1);
                } else out.closeFace();
            }
        }
    }
    if (out.positions.empty()) throw CookError("El archivo PLY no tiene ningún punto");
    if (!pointUvs.empty())
        for (int32_t v : out.vertices) out.uvs.push_back(size_t(v) < pointUvs.size() ? pointUvs[size_t(v)] : kNoUv);
    return out;
}

std::string writePly(const Geometry& g) {
    const Palette palette = paletteOf(g);
    const auto* pointColor = g.points.find<Vec3>(attr::color);
    const bool cloud = g.primCount() == 0;
    std::string out = "ply\nformat binary_little_endian 1.0\ncomment FRACTURE-FUSION\nelement vertex " + std::to_string(g.pointCount()) +
                      "\nproperty float x\nproperty float y\nproperty float z\n";
    const char* rgb = "property uchar red\nproperty uchar green\nproperty uchar blue\n";
    if (cloud && pointColor) out += rgb;
    if (!cloud) {
        out += "element face " + std::to_string(g.primCount()) + "\nproperty list uint int vertex_indices\n";
        if (palette.own) out += rgb;
    }
    out += "end_header\n";
    const auto color = [&](const Vec3& c) {
        for (int k = 0; k < 3; ++k) out += char(uint8_t(std::lround(std::clamp(c[k], 0.f, 1.f) * 255)));
    };
    const auto& p = g.positions();
    for (size_t i = 0; i < p.size(); ++i) {
        for (int k = 0; k < 3; ++k) put(out, p[i][k]);
        if (cloud && pointColor) color((*pointColor)[i]);
    }
    for (size_t f = 0; f < g.primCount(); ++f) {
        put(out, uint32_t(g.prim(f).size()));
        for (int32_t v : g.prim(f)) put(out, v);
        if (palette.own) color(palette.materials[size_t(palette.ofPrim[f])].color);
    }
    return out;
}

}  // namespace ff::formats
