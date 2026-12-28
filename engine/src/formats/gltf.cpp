// GLTF y GLB: el formato que entienden Blender, Unity, Unreal y los navegadores.
#include "formats/formats.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

namespace ff::formats {
namespace {

using Json = nlohmann::json;
constexpr uint32_t kMagic = 0x46546C67, kJson = 0x4E4F534A, kBin = 0x004E4942;
constexpr size_t kMostCorners = 200'000'000;
constexpr const char* kDamaged = "El archivo GLTF está dañado";

std::string decodeBase64(std::string_view text) {
    std::string out;
    uint32_t bits = 0;
    int count = 0;
    for (char c : text) {
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) continue;
        bits = bits << 6 | uint32_t(v);
        if ((count += 6) >= 8) out.push_back(char(bits >> (count -= 8) & 0xff));
    }
    return out;
}

std::string decodePercent(std::string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        int value = 0;
        if (text[i] == '%' && i + 2 < text.size() && std::from_chars(&text[i + 1], &text[i + 1] + 2, value, 16).ptr == &text[i + 1] + 2) {
            out.push_back(char(value));
            i += 2;
        } else out.push_back(text[i]);
    }
    return out;
}

class GltfReader {
public:
    GltfReader(const Json& doc, std::string_view chunk, std::filesystem::path folder, const ImportOptions& options)
        : doc_(doc), folder_(std::move(folder)), options_(options) {
        for (const Json& b : list("buffers")) {
            if (b.contains("uri")) buffers_.push_back(resource(b.at("uri").get<std::string>()));
            else buffers_.emplace_back(chunk);
        }
    }

    Parts read() {
        for (const Json& needed : list("extensionsRequired"))
            if (needed == "KHR_draco_mesh_compression" || needed == "EXT_meshopt_compression")
                throw CookError("La malla está comprimida. Expórtala otra vez sin compresión");
        for (const Json& m : list("materials")) out_.materials.push_back(material(m));
        const Json& nodes = list("nodes");
        std::vector<size_t> roots;
        if (const Json& scenes = list("scenes"); !scenes.empty()) {
            const size_t shown = index(doc_, "scene", 0);
            if (shown >= scenes.size()) throw CookError(kDamaged);
            if (scenes[shown].contains("nodes")) roots = scenes[shown].at("nodes").get<std::vector<size_t>>();
        } else {
            for (size_t i = 0; i < nodes.size(); ++i) roots.push_back(i);
        }
        for (size_t r : roots) visit(r, Eigen::Matrix4d::Identity(), 0);
        if (out_.positions.empty()) throw CookError("El archivo no tiene ninguna malla");
        return std::move(out_);
    }

private:
    const Json& list(const char* name) const {
        static const Json none = Json::array();
        const auto it = doc_.find(name);
        if (it == doc_.end()) return none;
        if (!it->is_array()) throw CookError(kDamaged);
        return *it;
    }
    static size_t index(const Json& from, const char* name, size_t other) {
        const auto it = from.find(name);
        if (it == from.end()) return other;
        const double v = it->get<double>();
        if (!(v >= 0 && v < 1e12)) throw CookError(kDamaged);
        return size_t(v);
    }
    static float real(const Json& from, const char* name, float other) {
        const auto it = from.find(name);
        return it == from.end() ? other : float(it->get<double>());
    }

    std::string resource(const std::string& uri) const {
        if (uri.starts_with("data:")) {
            const size_t comma = uri.find(',');
            if (comma == std::string::npos) throw CookError(kDamaged);
            return decodeBase64(std::string_view(uri).substr(comma + 1));
        }
        needs(options_, folder_ / fromUtf8(decodePercent(uri)));
        return readFile(folder_ / fromUtf8(decodePercent(uri)));
    }

    std::string_view view(size_t i, size_t& stride) const {
        const Json& views = list("bufferViews");
        if (i >= views.size()) throw CookError(kDamaged);
        const size_t buffer = index(views[i], "buffer", SIZE_MAX), first = index(views[i], "byteOffset", 0), size = index(views[i], "byteLength", 0);
        stride = index(views[i], "byteStride", 0);
        if (buffer >= buffers_.size() || first > buffers_[buffer].size() || size > buffers_[buffer].size() - first) throw CookError(kDamaged);
        return std::string_view(buffers_[buffer]).substr(first, size);
    }

    /// Valores de un accesor como números normales; `width` por fila.
    std::vector<double> values(size_t i, size_t width) const {
        const Json& accessors = list("accessors");
        if (i >= accessors.size()) throw CookError(kDamaged);
        const Json& a = accessors[i];
        const size_t count = index(a, "count", 0), type = index(a, "componentType", 0);
        const std::string shape = a.at("type").get<std::string>();
        if (shape != (width == 1 ? "SCALAR" : width == 2 ? "VEC2" : width == 3 ? "VEC3" : "VEC4")) throw CookError(kDamaged);
        if (a.contains("sparse")) throw CookError("El archivo usa datos dispersos, que no se pueden leer");
        const size_t one = type == 5120 || type == 5121 ? 1 : type == 5122 || type == 5123 ? 2 : type == 5125 || type == 5126 ? 4 : 0;
        if (one == 0) throw CookError(kDamaged);
        size_t stride = 0;
        std::string_view bytes = view(index(a, "bufferView", SIZE_MAX), stride);
        const size_t offset = index(a, "byteOffset", 0), size = one * width;
        if (stride == 0) stride = size;
        if (offset > bytes.size()) throw CookError(kDamaged);
        bytes.remove_prefix(offset);
        if (count > 0 && (size > bytes.size() || (count - 1) > (bytes.size() - size) / stride)) throw CookError(kDamaged);
        const bool whole = a.value("normalized", false);
        std::vector<double> out;
        out.reserve(count * width);
        for (size_t row = 0; row < count; ++row) {
            ByteReader in(bytes.substr(row * stride, size));
            for (size_t k = 0; k < width; ++k) {
                switch (type) {
                    case 5120: out.push_back(in.read<int8_t>() / (whole ? 127. : 1.)); break;
                    case 5121: out.push_back(in.read<uint8_t>() / (whole ? 255. : 1.)); break;
                    case 5122: out.push_back(in.read<int16_t>() / (whole ? 32767. : 1.)); break;
                    case 5123: out.push_back(in.read<uint16_t>() / (whole ? 65535. : 1.)); break;
                    case 5125: out.push_back(in.read<uint32_t>()); break;
                    default: out.push_back(in.read<float>());
                }
            }
        }
        return out;
    }

    int32_t image(const Json& slot) {
        const size_t texture = index(slot, "index", SIZE_MAX);
        const Json& all = list("textures");
        if (texture >= all.size()) throw CookError(kDamaged);
        const size_t source = index(all[texture], "source", SIZE_MAX);
        const Json& images = list("images");
        if (source >= images.size()) {
            warn(options_, "Una textura está en un formato que no se puede leer");
            return 0;
        }
        if (index(slot, "texCoord", 0) != 0) warn(options_, "Una textura usa unas segundas coordenadas; se ponen las primeras");
        if (const auto it = images_.find(source); it != images_.end()) return it->second;
        int32_t id = 0;
        try {
            const Json& im = images[source];
            size_t stride = 0;
            if (!im.contains("uri")) id = textures::add(std::string(view(index(im, "bufferView", SIZE_MAX), stride)), "textura " + std::to_string(source + 1));
            else if (const auto uri = im.at("uri").get<std::string>(); uri.starts_with("data:")) id = textures::add(resource(uri), "textura " + std::to_string(source + 1));
            else {
                needs(options_, folder_ / fromUtf8(decodePercent(uri)));
                id = textures::add(folder_ / fromUtf8(decodePercent(uri)));
            }
        } catch (const std::runtime_error& e) {
            warn(options_, e.what());
        }
        return images_[source] = id;
    }

    Material material(const Json& from) {
        Material m;
        Vec3 base = Vec3::Ones(), light = Vec3::Zero();
        float alpha = 1;
        m.roughness = m.metal = 1;
        if (const auto it = from.find("pbrMetallicRoughness"); it != from.end()) {
            const Json& p = *it;
            if (p.contains("baseColorFactor"))
                for (size_t k = 0; k < 4; ++k) (k < 3 ? base[Eigen::Index(k)] : alpha) = float(p.at("baseColorFactor").at(k).get<double>());
            m.roughness = std::clamp(real(p, "roughnessFactor", 1), 0.f, 1.f);
            m.metal = std::clamp(real(p, "metallicFactor", 1), 0.f, 1.f);
            if (p.contains("baseColorTexture")) m.texture = image(p.at("baseColorTexture"));
            if (p.contains("metallicRoughnessTexture") && (m.roughTexture = image(p.at("metallicRoughnessTexture"))) && m.metal > 0) {
                // El azul dice qué partes son de metal. Aquí es un valor por cara: se toma la media.
                const auto t = textures::get(m.roughTexture);
                double sum = 0;
                for (size_t i = 2; t && i < t->image().rgba.size(); i += 4) sum += t->image().rgba[i];
                if (t) m.metal *= float(sum / 255 / (double(t->width()) * t->height()));
            }
        }
        if (from.contains("emissiveFactor"))
            for (size_t k = 0; k < 3; ++k) light[Eigen::Index(k)] = float(from.at("emissiveFactor").at(k).get<double>());
        if (const auto it = from.find("extensions"); it != from.end()) {
            if (it->contains("KHR_materials_emissive_strength")) light *= real(it->at("KHR_materials_emissive_strength"), "emissiveStrength", 1);
            if (it->contains("KHR_materials_transmission")) m.glass = std::clamp(real(it->at("KHR_materials_transmission"), "transmissionFactor", 0), 0.f, 1.f);
        }
        if (from.value("alphaMode", "OPAQUE") == "BLEND" && alpha < 1) m.glass = std::max(m.glass, std::clamp(1 - alpha, 0.f, 1.f));
        if (from.contains("normalTexture")) warn(options_, "Los mapas de normales no se usan; para dar relieve, pon una imagen de relieve en un nodo «Material»");
        const float most = base.maxCoeff();
        if (light.maxCoeff() > 0) {
            m.emission = light.maxCoeff() / (most > 0.001f ? most : 1);
            if (!(most > 0.001f)) base = light / light.maxCoeff();
        }
        m.color = toDisplay(base).cwiseMin(1.f);
        return m;
    }

    void visit(size_t i, const Eigen::Matrix4d& parent, int depth) {
        const Json& nodes = list("nodes");
        // Cada objeto cuelga de un solo sitio. Si no, un archivo diminuto podría pedir millones de copias.
        if (i >= nodes.size() || depth > 100 || !visited_.insert(i).second) throw CookError(kDamaged);
        const Json& n = nodes[i];
        Eigen::Matrix4d local = Eigen::Matrix4d::Identity();
        if (n.contains("matrix")) {
            for (int k = 0; k < 16; ++k) local(k % 4, k / 4) = n.at("matrix").at(size_t(k)).get<double>();
        } else {
            Eigen::Affine3d t = Eigen::Affine3d::Identity();
            const auto vector = [&](const char* name, Vec3d other) {
                if (n.contains(name))
                    for (size_t k = 0; k < 3; ++k) other[Eigen::Index(k)] = n.at(name).at(k).get<double>();
                return other;
            };
            t.translate(vector("translation", Vec3d::Zero()));
            if (n.contains("rotation")) {
                const Json& r = n.at("rotation");
                const Eigen::Quaterniond q(r.at(3).get<double>(), r.at(0).get<double>(), r.at(1).get<double>(), r.at(2).get<double>());
                if (q.norm() > 1e-9) t.rotate(q.normalized());
            }
            t.scale(vector("scale", Vec3d::Ones()));
            local = t.matrix();
        }
        const Eigen::Matrix4d world = parent * local;
        if (n.contains("mesh")) {
            const Json& meshes = list("meshes");
            const size_t mesh = index(n, "mesh", 0);
            if (mesh >= meshes.size()) throw CookError(kDamaged);
            for (const Json& p : meshes[mesh].at("primitives")) primitive(p, world);
        }
        if (n.contains("children"))
            for (size_t child : n.at("children").get<std::vector<size_t>>()) visit(child, world, depth + 1);
    }

    /// Color de cada punto, en luz.
    std::vector<Vec3> colors(size_t accessor) const {
        const Json& all = list("accessors");
        if (accessor >= all.size()) throw CookError(kDamaged);
        const size_t width = all[accessor].at("type") == "VEC4" ? 4 : 3;
        const auto raw = values(accessor, width);
        std::vector<Vec3> out(raw.size() / width);
        for (size_t i = 0; i < out.size(); ++i)
            for (size_t k = 0; k < 3; ++k) out[i][Eigen::Index(k)] = float(std::clamp(raw[i * width + k], 0., 1.));
        return out;
    }

    /// El material multiplicado por el color de los puntos. Aquí el color es de cada cara.
    int32_t painted(int32_t material, const Vec3& tint) {
        if ((tint - Vec3::Ones()).norm() < 1e-3f || !tint.allFinite()) return material;
        const auto [it, isNew] = tinted_.try_emplace({material, tint.x(), tint.y(), tint.z()}, int32_t(out_.materials.size()));
        if (isNew) {
            Material m;
            if (material >= 0) m = out_.materials[size_t(material)];
            else m.color = Vec3::Ones();
            m.color = toDisplay(toLinear(m.color).cwiseProduct(tint));
            out_.materials.push_back(m);
        }
        return it->second;
    }

    void primitive(const Json& p, const Eigen::Matrix4d& world) {
        const size_t mode = index(p, "mode", 4);
        if (mode != 0 && mode < 4) return;  // líneas
        const Json& attributes = p.at("attributes");
        if (!attributes.contains("POSITION")) return;
        const auto positions = values(index(attributes, "POSITION", 0), 3);
        const size_t count = positions.size() / 3, base = out_.positions.size();
        if (base + count > kMostCorners) throw CookError("El archivo tiene demasiados puntos");
        for (size_t i = 0; i < count; ++i) {
            const Eigen::Vector4d q = world * Eigen::Vector4d(positions[3 * i], positions[3 * i + 1], positions[3 * i + 2], 1);
            out_.positions.push_back(q.head<3>().cast<float>());
        }
        if (mode == 0) return;
        std::vector<double> uvs, order;
        if (attributes.contains("TEXCOORD_0")) uvs = values(index(attributes, "TEXCOORD_0", 0), 2);
        if (p.contains("indices")) order = values(index(p, "indices", 0), 1);
        else
            for (size_t i = 0; i < count; ++i) order.push_back(double(i));
        if (out_.vertices.size() + 3 * order.size() > kMostCorners) throw CookError("El archivo tiene demasiadas caras");
        const std::vector<Vec3> tints = attributes.contains("COLOR_0") ? colors(index(attributes, "COLOR_0", 0)) : std::vector<Vec3>{};
        const size_t given = index(p, "material", SIZE_MAX);
        const int32_t material = given < list("materials").size() ? int32_t(given) : -1;
        // Una escala negativa da la vuelta a las caras.
        const bool mirrored = world.topLeftCorner<3, 3>().determinant() < 0;
        const auto face = [&](size_t a, size_t b, size_t c) {
            if (mirrored) std::swap(b, c);
            for (size_t k : {a, b, c}) {
                if (!(order[k] < double(count))) throw CookError(kDamaged);
                const auto v = size_t(order[k]);
                out_.vertices.push_back(int32_t(base + v));
                out_.uvs.push_back(2 * v + 1 < uvs.size() ? Vec2(float(uvs[2 * v]), 1 - float(uvs[2 * v + 1])) : kNoUv);
            }
            Vec3 tint = Vec3::Ones();
            if (!tints.empty()) {
                tint.setZero();
                for (size_t k : {a, b, c})
                    if (order[k] < double(tints.size())) tint += tints[size_t(order[k])] / 3;
            }
            out_.closeFace(painted(material, tint));
        };
        if (mode == 4)
            for (size_t k = 0; k + 2 < order.size(); k += 3) face(k, k + 1, k + 2);
        else
            for (size_t k = 0; k + 2 < order.size(); ++k) {
                if (mode == 6) face(0, k + 1, k + 2);
                else if (k % 2 == 0) face(k, k + 1, k + 2);
                else face(k + 1, k, k + 2);
            }
    }

    const Json& doc_;
    std::filesystem::path folder_;
    const ImportOptions& options_;
    std::vector<std::string> buffers_;
    std::map<size_t, int32_t> images_;
    std::set<size_t> visited_;
    std::map<std::tuple<int32_t, float, float, float>, int32_t> tinted_;
    Parts out_;
};

}  // namespace

Parts readGltf(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options) {
    std::string_view text = bytes, chunk;
    uint32_t magic = 0;
    if (bytes.size() >= 4) std::memcpy(&magic, bytes.data(), 4);
    if (magic == kMagic) {
        ByteReader in(bytes);
        in.take(4);
        if (in.read<uint32_t>() != 2) throw CookError("Solo se puede leer la versión 2 de GLB");
        in.take(4);
        text = {};
        while (in.left() >= 8) {
            const uint32_t size = in.read<uint32_t>(), type = in.read<uint32_t>();
            const auto data = in.take(size);
            if (type == kJson && text.empty()) text = data;
            else if (type == kBin && chunk.empty()) chunk = data;
        }
    }
    try {
        const Json doc = Json::parse(text);
        return GltfReader(doc, chunk, path.parent_path(), options).read();
    } catch (const Json::exception&) {
        throw CookError(kDamaged);
    }
}

std::string writeGlb(const Geometry& g) {
    const TriMesh mesh = triangulate(g);
    const std::vector<Vec3> normals = cornerNormals(g, mesh);
    const std::vector<Vec2> uvs = cornerUvs(g);
    const auto& points = g.positions();

    Json doc = {{"asset", {{"version", "2.0"}, {"generator", "FRACTURE-FUSION"}}}, {"scene", 0}};
    Json accessors = Json::array(), views = Json::array(), materials = Json::array(), images = Json::array(), list = Json::array(),
         meshes = Json::array(), nodes = Json::array();
    std::string data;
    const auto addView = [&](std::string_view bytes, int target) {
        while (data.size() % 4) data.push_back(0);
        Json v = {{"buffer", 0}, {"byteOffset", data.size()}, {"byteLength", bytes.size()}};
        if (target) v["target"] = target;
        views.push_back(std::move(v));
        data.append(bytes);
        return views.size() - 1;
    };
    const auto addAccessor = [&](std::string_view bytes, int target, int component, size_t count, const char* type) {
        const size_t v = addView(bytes, target);
        accessors.push_back({{"bufferView", v}, {"componentType", component}, {"count", count}, {"type", type}});
        return accessors.size() - 1;
    };
    const auto bytesOf = [](const auto& v) { return std::string_view(reinterpret_cast<const char*>(v.data()), v.size() * sizeof v[0]); };

    std::map<std::pair<int32_t, bool>, size_t> written;
    const auto image = [&](int32_t id, bool rough = false) -> Json {
        const auto [it, isNew] = written.try_emplace({id, rough}, images.size());
        if (isNew) {
            std::string bytes = textures::source(id).bytes;
            if (rough) {
                // El verde es la rugosidad y el azul multiplica al metal, que aquí va aparte.
                Image im = decodeImage(bytes, "textura");
                for (size_t i = 0; i < im.rgba.size(); i += 4) im.rgba[i] = im.rgba[i + 2] = im.rgba[i + 3] = 255;
                bytes = encodePng(im);
            }
            const bool jpeg = bytes.starts_with("\xff\xd8");
            if (!jpeg && !bytes.starts_with("\x89PNG")) bytes = encodePng(decodeImage(bytes, "textura"));
            images.push_back({{"bufferView", addView(bytes, 0)}, {"mimeType", jpeg ? "image/jpeg" : "image/png"}});
            list.push_back({{"source", it->second}, {"sampler", 0}});
        }
        return {{"index", it->second}};
    };
    // Con muchos colores lisos, como en un escaneado, el color va en los puntos:
    // un material por color daría miles de partes que ningún programa mueve con soltura.
    Palette palette = paletteOf(g);
    std::vector<Vec3> tint;
    if (palette.materials.size() > 64) {
        std::map<std::tuple<float, float, float>, int32_t> plain;
        std::vector<Material> kept;
        std::vector<int32_t> to;
        for (Material m : palette.materials) {
            const bool simple = !m.texture && !m.roughTexture && !m.bumpTexture && m.emission <= 0;
            tint.push_back(simple ? Vec3(toLinear(m.color).cwiseMin(1.f)) : Vec3(Vec3::Ones()));
            if (simple) m.color = Vec3::Ones();
            const auto next = int32_t(kept.size());
            const int32_t at = simple ? plain.try_emplace({m.roughness, m.metal, m.glass}, next).first->second : next;
            if (at == next) kept.push_back(m);
            to.push_back(at);
        }
        std::vector<Vec3> ofPrim;
        for (int32_t& i : palette.ofPrim) ofPrim.push_back(tint[size_t(i)]), i = to[size_t(i)];
        tint = std::move(ofPrim);
        palette.materials = std::move(kept);
    }
    std::vector<std::string> extensions;
    const auto extension = [&](Json& m, const char* name, Json value) {
        m["extensions"][name] = std::move(value);
        if (std::find(extensions.begin(), extensions.end(), name) == extensions.end()) extensions.push_back(name);
    };
    for (const Material& m : palette.materials) {
        const Vec3 c = toLinear(m.color).cwiseMin(1.f);
        const auto color = [](const Vec3& v) { return Json::array({v.x(), v.y(), v.z()}); };
        Json p = {{"baseColorFactor", {c.x(), c.y(), c.z(), 1}}, {"metallicFactor", m.metal}, {"roughnessFactor", m.roughness}};
        if (m.texture) p["baseColorTexture"] = image(m.texture);
        if (m.roughTexture) p["metallicRoughnessTexture"] = image(m.roughTexture, true);
        Json out = {{"pbrMetallicRoughness", std::move(p)}, {"doubleSided", true}};
        if (m.emission > 0) {
            out["emissiveFactor"] = color(c);
            if (m.emission != 1) extension(out, "KHR_materials_emissive_strength", {{"emissiveStrength", m.emission}});
        }
        if (m.glass > 0) extension(out, "KHR_materials_transmission", {{"transmissionFactor", m.glass}});
        materials.push_back(std::move(out));
    }

    // Un objeto por pieza y, dentro, una parte por material.
    const auto* piece = g.prims.find<int32_t>(attr::piece);
    std::map<int32_t, std::map<int32_t, std::vector<size_t>>> groups;
    for (size_t t = 0; t < mesh.tris.size(); ++t) {
        const auto f = size_t(mesh.sourcePrim[t]);
        groups[piece ? (*piece)[f] : -1][palette.ofPrim[f]].push_back(t);
    }
    const auto uvOf = [&](size_t t, int k) {
        const auto f = size_t(mesh.sourcePrim[t]);
        const auto prim = g.prim(f);
        const auto at = std::find(prim.begin(), prim.end(), mesh.tris[t][size_t(k)]) - prim.begin();
        return uvs[size_t(g.primStarts()[f]) + size_t(at)];
    };
    struct Corner {
        int32_t point;
        std::array<float, 8> rest;  ///< Normal, imagen y color.
        bool operator==(const Corner&) const = default;
    };
    struct CornerHash {
        size_t operator()(const Corner& c) const {
            uint64_t h = uint64_t(c.point) * 0x9e3779b97f4a7c15ull;
            for (float v : c.rest) {
                uint32_t bits;
                std::memcpy(&bits, &v, 4);
                h = (h ^ bits) * 0x100000001b3ull;
            }
            return size_t(h ^ h >> 29);
        }
    };
    for (const auto& [number, parts] : groups) {
        Json primitives = Json::array();
        for (const auto& [material, tris] : parts) {
            std::vector<float> p, n, uv, rgb;
            std::vector<uint32_t> order;
            std::unordered_map<Corner, uint32_t, CornerHash> known;
            const Material& m = palette.materials[size_t(material)];
            const bool mapped = m.texture || m.roughTexture;
            Bounds box;
            for (size_t t : tris)
                for (int k = 0; k < 3; ++k) {
                    const int32_t v = mesh.tris[t][size_t(k)];
                    Vec3 normal = normals[3 * t + size_t(k)];
                    if (!(std::abs(normal.norm() - 1) < 1e-3f)) normal = Vec3::UnitY();
                    const Vec3 c = tint.empty() ? Vec3(Vec3::Ones()) : tint[size_t(mesh.sourcePrim[t])];
                    const Vec2 at = mapped ? uvOf(t, k) : Vec2(0, 1);
                    // + 0 convierte el menos cero en cero, que es el mismo valor con otros bits.
                    const Corner corner{v, {normal.x() + 0.f, normal.y() + 0.f, normal.z() + 0.f, at.x() + 0.f, 1 - at.y(), c.x(), c.y(), c.z()}};
                    const auto [it, isNew] = known.try_emplace(corner, uint32_t(known.size()));
                    order.push_back(it->second);
                    if (!isNew) continue;
                    const Vec3& q = points[size_t(v)];
                    box.expand(q);
                    p.insert(p.end(), {q.x(), q.y(), q.z()});
                    n.insert(n.end(), corner.rest.begin(), corner.rest.begin() + 3);
                    uv.insert(uv.end(), corner.rest.begin() + 3, corner.rest.begin() + 5);
                    rgb.insert(rgb.end(), corner.rest.begin() + 5, corner.rest.end());
                }
            Json attributes = {{"POSITION", addAccessor(bytesOf(p), 34962, 5126, known.size(), "VEC3")}};
            accessors.back()["min"] = {box.min.x(), box.min.y(), box.min.z()};
            accessors.back()["max"] = {box.max.x(), box.max.y(), box.max.z()};
            attributes["NORMAL"] = addAccessor(bytesOf(n), 34962, 5126, known.size(), "VEC3");
            if (mapped) attributes["TEXCOORD_0"] = addAccessor(bytesOf(uv), 34962, 5126, known.size(), "VEC2");
            if (!tint.empty()) attributes["COLOR_0"] = addAccessor(bytesOf(rgb), 34962, 5126, known.size(), "VEC3");
            const size_t indices = addAccessor(bytesOf(order), 34963, 5125, order.size(), "SCALAR");
            primitives.push_back({{"attributes", std::move(attributes)}, {"indices", indices}, {"material", material}});
        }
        nodes.push_back({{"mesh", meshes.size()}, {"name", number < 0 ? std::string("objeto") : "pieza_" + std::to_string(number)}});
        meshes.push_back({{"primitives", std::move(primitives)}});
    }
    std::vector<float> loose;
    std::vector<uint8_t> used(points.size(), 0);
    for (int32_t v : g.vertices()) used[size_t(v)] = 1;
    Bounds box;
    for (size_t i = 0; i < points.size(); ++i)
        if (!used[i]) {
            loose.insert(loose.end(), {points[i].x(), points[i].y(), points[i].z()});
            box.expand(points[i]);
        }
    if (!loose.empty()) {
        const size_t p = addAccessor(bytesOf(loose), 34962, 5126, loose.size() / 3, "VEC3");
        accessors.back()["min"] = {box.min.x(), box.min.y(), box.min.z()};
        accessors.back()["max"] = {box.max.x(), box.max.y(), box.max.z()};
        nodes.push_back({{"mesh", meshes.size()}, {"name", "puntos"}});
        meshes.push_back({{"primitives", Json::array({{{"attributes", {{"POSITION", p}}}, {"mode", 0}}})}});
    }
    if (nodes.empty()) throw CookError("No hay nada que guardar");

    std::vector<size_t> all(nodes.size());
    for (size_t i = 0; i < all.size(); ++i) all[i] = i;
    doc["scenes"] = Json::array({{{"nodes", all}}});
    doc["nodes"] = std::move(nodes);
    doc["meshes"] = std::move(meshes);
    if (!materials.empty()) doc["materials"] = std::move(materials);
    if (!images.empty()) {
        doc["images"] = std::move(images);
        doc["textures"] = std::move(list);
        doc["samplers"] = Json::array({{{"wrapS", 10497}, {"wrapT", 10497}}});
    }
    if (!extensions.empty()) doc["extensionsUsed"] = extensions;
    doc["accessors"] = std::move(accessors);
    doc["bufferViews"] = std::move(views);
    while (data.size() % 4) data.push_back(0);
    doc["buffers"] = Json::array({{{"byteLength", data.size()}}});
    std::string text = doc.dump();
    while (text.size() % 4) text.push_back(' ');

    std::string out;
    const uint64_t total = 28 + uint64_t(text.size()) + data.size();
    if (total > std::numeric_limits<uint32_t>::max()) throw CookError("El resultado no cabe en un GLB, que admite 4 GB");
    out.reserve(total);
    for (uint32_t v : {kMagic, 2u, uint32_t(total), uint32_t(text.size()), kJson}) put(out, v);
    out += text;
    put(out, uint32_t(data.size()));
    put(out, kBin);
    return out += data;
}

}  // namespace ff::formats
