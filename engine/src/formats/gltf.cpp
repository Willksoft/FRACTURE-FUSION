// GLTF y GLB: el formato que entienden Blender, Unity, Unreal y los navegadores.
#include "formats/formats.h"
#include "formats/gltf_rig.h"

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

    std::unique_ptr<GltfRig> read(Parts& out) {
        for (const Json& needed : list("extensionsRequired"))
            if (needed == "KHR_draco_mesh_compression" || needed == "EXT_meshopt_compression")
                throw CookError("La malla está comprimida. Expórtala otra vez sin compresión");
        for (const Json& m : list("materials")) out_.materials.push_back(material(m));
        readNodes();
        const Json& nodes = list("nodes");
        std::vector<size_t> roots;
        if (const Json& scenes = list("scenes"); !scenes.empty()) {
            const size_t shown = index(doc_, "scene", 0);
            if (shown >= scenes.size()) throw CookError(kDamaged);
            if (scenes[shown].contains("nodes")) roots = scenes[shown].at("nodes").get<std::vector<size_t>>();
        } else {
            for (size_t i = 0; i < nodes.size(); ++i)
                if (rig_->nodes[i].parent < 0) roots.push_back(i);
        }
        places_ = rig_->places(rig_->nodes);
        visit(std::move(roots));
        if (rig_->pointCount == 0) throw CookError("El archivo no tiene ninguna malla");
        readAnimations();
        out_.positions = rig_->rest();
        out = std::move(out_);
        return std::move(rig_);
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

    /// Bytes de `count` filas de `size` bytes, comprobando que están todas.
    std::string_view rowsOf(const Json& from, size_t count, size_t size, size_t& stride) const {
        std::string_view bytes = view(index(from, "bufferView", SIZE_MAX), stride);
        const size_t offset = index(from, "byteOffset", 0);
        if (stride == 0) stride = size;
        if (offset > bytes.size()) throw CookError(kDamaged);
        bytes.remove_prefix(offset);
        if (count > 0 && (size > bytes.size() || (count - 1) > (bytes.size() - size) / stride)) throw CookError(kDamaged);
        return bytes;
    }
    static size_t bytesPer(size_t type) {
        const size_t one = type == 5120 || type == 5121 ? 1 : type == 5122 || type == 5123 ? 2 : type == 5125 || type == 5126 ? 4 : 0;
        if (one == 0) throw CookError(kDamaged);
        return one;
    }
    static void readRow(std::string_view bytes, size_t type, bool whole, size_t width, double* out) {
        ByteReader in(bytes);
        for (size_t k = 0; k < width; ++k) {
            switch (type) {
                case 5120: out[k] = in.read<int8_t>() / (whole ? 127. : 1.); break;
                case 5121: out[k] = in.read<uint8_t>() / (whole ? 255. : 1.); break;
                case 5122: out[k] = in.read<int16_t>() / (whole ? 32767. : 1.); break;
                case 5123: out[k] = in.read<uint16_t>() / (whole ? 65535. : 1.); break;
                case 5125: out[k] = in.read<uint32_t>(); break;
                default: out[k] = in.read<float>();
            }
        }
    }

    /// Valores de un accesor como números normales; `width` por fila.
    std::vector<double> values(size_t i, size_t width) const {
        const Json& accessors = list("accessors");
        if (i >= accessors.size()) throw CookError(kDamaged);
        const Json& a = accessors[i];
        const size_t count = index(a, "count", 0), type = index(a, "componentType", 0);
        const std::string shape = a.at("type").get<std::string>();
        const char* wanted = width == 1 ? "SCALAR" : width == 2 ? "VEC2" : width == 3 ? "VEC3" : width == 4 ? "VEC4" : "MAT4";
        if (shape != wanted || count > kMostCorners) throw CookError(kDamaged);
        const bool whole = a.value("normalized", false);
        const size_t size = bytesPer(type) * width;
        std::vector<double> out(count * width, 0);
        if (a.contains("bufferView")) {
            size_t stride = 0;
            const std::string_view bytes = rowsOf(a, count, size, stride);
            for (size_t row = 0; row < count; ++row) readRow(bytes.substr(row * stride, size), type, whole, width, &out[row * width]);
        }
        if (const auto it = a.find("sparse"); it != a.end()) {
            // Solo trae las filas que cambian, con su número.
            const size_t changed = index(*it, "count", 0);
            const Json &where = it->at("indices"), &what = it->at("values");
            const size_t whereType = index(where, "componentType", 0), one = bytesPer(whereType);
            size_t whereStride = 0, whatStride = 0;
            const std::string_view rows = rowsOf(where, changed, one, whereStride), bytes = rowsOf(what, changed, size, whatStride);
            for (size_t k = 0; k < changed; ++k) {
                double row = 0;
                readRow(rows.substr(k * whereStride, one), whereType, false, 1, &row);
                if (!(row >= 0 && row < double(count))) throw CookError(kDamaged);
                readRow(bytes.substr(k * whatStride, size), type, whole, width, &out[size_t(row) * width]);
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
        if (from.value("alphaMode", "OPAQUE") == "OPAQUE") m.texture = textures::addOpaque(m.texture);
        if (from.value("alphaMode", "OPAQUE") == "BLEND" && alpha < 1) m.glass = std::max(m.glass, std::clamp(1 - alpha, 0.f, 1.f));
        if (const auto it = from.find("normalTexture"); it != from.end()) {
            m.normalTexture = image(*it);
            m.normalAmount = real(*it, "scale", 1);
        }
        const float most = base.maxCoeff();
        if (light.maxCoeff() > 0) {
            m.emission = light.maxCoeff() / (most > 0.001f ? most : 1);
            if (!(most > 0.001f)) base = light / light.maxCoeff();
        }
        m.color = toDisplay(base).cwiseMin(1.f);
        return m;
    }

    void readNodes() {
        const Json& all = list("nodes");
        rig_->nodes.resize(all.size());
        for (size_t i = 0; i < all.size(); ++i) {
            const Json& n = all[i];
            GltfRig::Node& out = rig_->nodes[i];
            if (n.contains("matrix")) {
                out.fixed = true;
                for (int k = 0; k < 16; ++k) out.matrix(k % 4, k / 4) = n.at("matrix").at(size_t(k)).get<double>();
            }
            const auto vector = [&](const char* name, Vec3d& target) {
                if (n.contains(name))
                    for (size_t k = 0; k < 3; ++k) target[Eigen::Index(k)] = n.at(name).at(k).get<double>();
            };
            vector("translation", out.move);
            vector("scale", out.scale);
            if (n.contains("rotation"))
                for (size_t k = 0; k < 4; ++k) out.turn.coeffs()[Eigen::Index(k)] = n.at("rotation").at(k).get<double>();
            if (n.contains("weights")) out.weights = n.at("weights").get<std::vector<double>>();
            if (!n.contains("children")) continue;
            // Cada objeto cuelga de un solo sitio. Si no, un archivo diminuto podría pedir millones de copias.
            for (const size_t child : n.at("children").get<std::vector<size_t>>()) {
                if (child >= all.size() || rig_->nodes[child].parent >= 0) throw CookError(kDamaged);
                rig_->nodes[child].parent = int64_t(i);
                out.children.push_back(child);
            }
        }
        rig_->sortNodes();
        for (const Json& s : list("skins")) {
            GltfRig::Skin skin;
            skin.joints = s.at("joints").get<std::vector<size_t>>();
            for (size_t j : skin.joints)
                if (j >= all.size()) throw CookError(kDamaged);
            skin.inverse.assign(skin.joints.size(), Eigen::Matrix4d::Identity());
            if (s.contains("inverseBindMatrices")) {
                const auto raw = values(index(s, "inverseBindMatrices", 0), 16);
                if (raw.size() < 16 * skin.joints.size()) throw CookError(kDamaged);
                for (size_t k = 0; k < 16 * skin.joints.size(); ++k) skin.inverse[k / 16](Eigen::Index(k % 4), Eigen::Index(k % 16 / 4)) = raw[k];
            }
            rig_->skins.push_back(std::move(skin));
        }
    }

    void readAnimations() {
        for (const Json& a : list("animations")) {
            std::vector<GltfRig::Channel> channels;
            Rig::Clip clip{a.value("name", "Animación " + std::to_string(rig_->clips.size() + 1)), 0};
            const Json& samplers = a.at("samplers");
            for (const Json& c : a.at("channels")) {
                using Path = GltfRig::Channel::Path;
                using Mode = GltfRig::Channel::Mode;
                const Json& target = c.at("target");
                const std::string path = target.at("path").get<std::string>();
                const size_t sampler = index(c, "sampler", SIZE_MAX);
                if (!target.contains("node")) continue;
                if (sampler >= samplers.size()) throw CookError(kDamaged);
                GltfRig::Channel out;
                out.node = index(target, "node", 0);
                if (out.node >= rig_->nodes.size()) throw CookError(kDamaged);
                if (path == "translation") out.path = Path::Move;
                else if (path == "scale") out.path = Path::Scale;
                else if (path == "rotation") out.path = Path::Turn;
                else if (path == "weights") out.path = Path::Weights;
                else continue;
                const std::string mode = samplers[sampler].value("interpolation", "LINEAR");
                out.mode = mode == "STEP" ? Mode::Step : mode == "CUBICSPLINE" ? Mode::Cubic : Mode::Linear;
                out.times = values(index(samplers[sampler], "input", SIZE_MAX), 1);
                if (out.times.empty()) continue;
                out.values = values(index(samplers[sampler], "output", SIZE_MAX), out.path == Path::Weights ? 1 : out.path == Path::Turn ? 4 : 3);
                const size_t blocks = out.times.size() * (out.mode == Mode::Cubic ? 3 : 1);
                out.width = out.path == Path::Weights ? out.values.size() / blocks : out.path == Path::Turn ? 4 : 3;
                if (out.width == 0 || out.values.size() < blocks * out.width) throw CookError(kDamaged);
                if (std::isfinite(out.times.back())) clip.seconds = std::max(clip.seconds, out.times.back());
                channels.push_back(std::move(out));
            }
            rig_->animations.push_back(std::move(channels));
            rig_->clips.push_back(std::move(clip));
        }
    }

    void visit(std::vector<size_t> roots) {
        const Json& nodes = list("nodes");
        const Json& meshes = list("meshes");
        std::set<size_t> visited;
        std::reverse(roots.begin(), roots.end());
        while (!roots.empty()) {
            const size_t i = roots.back();
            roots.pop_back();
            if (i >= nodes.size() || !visited.insert(i).second) throw CookError(kDamaged);
            if (nodes[i].contains("mesh")) {
                const size_t mesh = index(nodes[i], "mesh", 0);
                if (mesh >= meshes.size()) throw CookError(kDamaged);
                if (rig_->nodes[i].weights.empty() && meshes[mesh].contains("weights")) rig_->nodes[i].weights = meshes[mesh].at("weights").get<std::vector<double>>();
                const size_t skin = index(nodes[i], "skin", SIZE_MAX);
                if (skin != SIZE_MAX && (skin >= rig_->skins.size() || rig_->skins[skin].joints.empty())) throw CookError(kDamaged);
                for (const Json& p : meshes[mesh].at("primitives")) primitive(p, i, skin == SIZE_MAX ? -1 : int64_t(skin));
            }
            const auto& children = rig_->nodes[i].children;
            roots.insert(roots.end(), children.rbegin(), children.rend());
        }
    }

    /// Huesos y pesos de cada punto. Los pesos de cada uno suman 1.
    void readSkin(const Json& attributes, GltfRig::Piece& piece, size_t count) const {
        std::vector<std::vector<double>> joints, weights;
        for (int set = 0; set < 4; ++set) {
            const std::string j = "JOINTS_" + std::to_string(set), w = "WEIGHTS_" + std::to_string(set);
            if (!attributes.contains(j) || !attributes.contains(w)) break;
            joints.push_back(values(index(attributes, j.c_str(), 0), 4));
            weights.push_back(values(index(attributes, w.c_str(), 0), 4));
            if (joints.back().size() < 4 * count || weights.back().size() < 4 * count) throw CookError(kDamaged);
        }
        if (joints.empty()) {
            piece.skin = -1;
            return;
        }
        const auto bones = double(rig_->skins[size_t(piece.skin)].joints.size());
        piece.influences = 4 * joints.size();
        for (size_t i = 0; i < count; ++i) {
            const size_t first = piece.weights.size();
            float sum = 0;
            for (size_t k = 0; k < piece.influences; ++k) {
                const double j = joints[k / 4][4 * i + k % 4];
                const auto w = float(weights[k / 4][4 * i + k % 4]);
                if (w > 0 && !(j < bones)) throw CookError(kDamaged);
                piece.joints.push_back(w > 0 ? uint32_t(j) : 0);
                piece.weights.push_back(w > 0 ? w : 0);
                sum += piece.weights.back();
            }
            if (sum > 0)
                for (size_t k = first; k < piece.weights.size(); ++k) piece.weights[k] /= sum;
            else piece.weights[first] = 1;
        }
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

    void primitive(const Json& p, size_t node, int64_t skin) {
        const size_t mode = index(p, "mode", 4);
        if (mode != 0 && mode < 4) return;  // líneas
        const Json& attributes = p.at("attributes");
        if (!attributes.contains("POSITION")) return;
        const auto points = [&](size_t accessor) {
            const auto raw = values(accessor, 3);
            std::vector<Vec3> out(raw.size() / 3);
            for (size_t i = 0; i < raw.size(); ++i) out[i / 3][Eigen::Index(i % 3)] = float(raw[i]);
            return out;
        };
        GltfRig::Piece piece;
        piece.node = node;
        piece.skin = skin;
        piece.points = points(index(attributes, "POSITION", 0));
        const size_t count = piece.points.size(), base = piece.base = rig_->pointCount;
        if (base + count > kMostCorners) throw CookError("El archivo tiene demasiados puntos");
        if (skin >= 0) readSkin(attributes, piece, count);
        if (const auto it = p.find("targets"); it != p.end())
            for (const Json& target : *it) {
                piece.shapes.push_back(target.contains("POSITION") ? points(index(target, "POSITION", 0)) : std::vector<Vec3>(count, Vec3::Zero()));
                if (piece.shapes.back().size() != count) throw CookError(kDamaged);
            }
        // Una escala negativa da la vuelta a las caras.
        const Eigen::Matrix4d world = piece.skin < 0 || count == 0 ? places_[node]
            : Eigen::Matrix4d(places_[rig_->skins[size_t(skin)].joints[piece.joints[0]]] * rig_->skins[size_t(skin)].inverse[piece.joints[0]]);
        const bool mirrored = world.topLeftCorner<3, 3>().determinant() < 0;
        rig_->pointCount += count;
        rig_->pieces.push_back(std::move(piece));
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
    std::unique_ptr<GltfRig> rig_ = std::make_unique<GltfRig>();
    std::vector<Eigen::Matrix4d> places_;  ///< De cada objeto, sin animar.
    std::map<std::tuple<int32_t, float, float, float>, int32_t> tinted_;
    Parts out_;
};

}  // namespace

std::unique_ptr<Rig> gltfRig(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts) {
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
        return GltfReader(doc, chunk, path.parent_path(), options).read(parts);
    } catch (const Json::exception&) {
        throw CookError(kDamaged);
    }
}

Parts readGltf(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options) {
    Parts parts;
    gltfRig(bytes, path, options, parts);
    return parts;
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
            const bool simple = !m.usesImages() && m.emission <= 0;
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
        if (m.normalTexture) {
            out["normalTexture"] = image(m.normalTexture);
            out["normalTexture"]["scale"] = m.normalAmount;
        }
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
            const bool mapped = m.texture || m.roughTexture || m.normalTexture;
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
