// Leer Alembic. El archivo es un árbol de grupos y bloques de datos («Ogawa»):
// un grupo es una lista de posiciones, y las que llevan el bit más alto son datos.
#include "ff/files.h"
#include "ff/image.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"
#include "formats/alembic.h"

#include <Eigen/Geometry>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>

namespace ff::formats {
namespace {

constexpr uint64_t kIsData = uint64_t(1) << 63;
constexpr const char* kDamaged = "El archivo de Alembic está dañado";

struct Times {
    double step = 1;
    std::vector<double> samples{0};
    double at(uint32_t i) const {
        const size_t n = samples.size();
        return samples[i % n] + double(i / n) * step;
    }
};

struct Property {
    enum Kind { Compound, Scalar, Array } kind = Compound;
    int pod = 0, extent = 1;
    uint32_t count = 0, first = 0, last = 0, times = 0;
    std::string name, meta;
    std::vector<uint64_t> samples;     ///< Posición de cada bloque guardado.
    std::vector<Property> children;

    const Property* child(std::string_view wanted) const {
        for (const Property& p : children)
            if (p.name == wanted) return &p;
        return nullptr;
    }
    /// Los valores que no cambian se guardan una vez.
    size_t stored(uint32_t i) const {
        if (first == 0 && last == 0) return 0;
        if (i < first) return 0;
        return i >= last ? last - first + 1 : i - first + 1;
    }
};

struct Object {
    std::string name, meta;
    Property properties;
    std::vector<Object> children;
};

/// Valor de «clave=valor;clave=valor».
std::string_view metaValue(std::string_view meta, std::string_view key) {
    while (!meta.empty()) {
        const auto pair = meta.substr(0, meta.find(';'));
        if (pair.size() > key.size() && pair.starts_with(key) && pair[key.size()] == '=') return pair.substr(key.size() + 1);
        if (pair.size() == meta.size()) break;
        meta.remove_prefix(pair.size() + 1);
    }
    return {};
}

int podSize(int pod) {
    constexpr int sizes[] = {1, 1, 1, 2, 2, 4, 4, 8, 8, 2, 4, 8};
    return pod < 12 ? sizes[pod] : 0;
}

template <class T, class Out>
void convert(std::string_view bytes, std::vector<Out>& out) {
    out.resize(bytes.size() / sizeof(T));
    for (size_t i = 0; i < out.size(); ++i) {
        T v;
        std::memcpy(&v, bytes.data() + i * sizeof(T), sizeof(T));
        out[i] = static_cast<Out>(v);
    }
}

template <class Out>
std::vector<Out> numbers(std::string_view bytes, int pod) {
    std::vector<Out> out;
    switch (pod) {
        case 0: case 1: convert<uint8_t>(bytes, out); break;
        case 2: convert<int8_t>(bytes, out); break;
        case 3: convert<uint16_t>(bytes, out); break;
        case 4: convert<int16_t>(bytes, out); break;
        case 5: convert<uint32_t>(bytes, out); break;
        case 6: convert<int32_t>(bytes, out); break;
        case 7: convert<uint64_t>(bytes, out); break;
        case 8: convert<int64_t>(bytes, out); break;
        case 9: convert<Eigen::half>(bytes, out); break;
        case 10: convert<float>(bytes, out); break;
        case 11: convert<double>(bytes, out); break;
        default: break;
    }
    return out;
}

/// Dos valores guardados y cuánto hay del segundo.
struct Between {
    uint32_t a = 0, b = 0;
    double mix = 0;
};

enum class Scope { Whole, Face, Point, Corner };

/// Valores repartidos por la malla: coordenadas de textura o colores.
struct Spread {
    std::vector<float> values;
    std::vector<uint32_t> indices;
    int extent = 1;
    Scope scope = Scope::Corner;
    size_t count() const { return indices.empty() ? values.size() / size_t(extent) : indices.size(); }
    /// Nulo si no hay valor para ese número.
    const float* at(size_t i) const {
        if (!indices.empty()) {
            if (i >= indices.size()) return nullptr;
            i = indices[i];
        }
        return (i + 1) * size_t(extent) <= values.size() ? &values[i * size_t(extent)] : nullptr;
    }
};

}  // namespace

struct AbcFile::Impl {
    mutable std::ifstream file;
    mutable std::mutex mutex;
    uint64_t size = 0;
    std::vector<Times> times;
    std::vector<std::string> metas{""};
    Object root;
    size_t parsed = 0;  ///< Cosas leídas: un archivo dañado podría repetirse sin fin.
    double start = 0, end = 0;
    bool moves = false;

    // --- El árbol del archivo

    std::string bytes(uint64_t at, uint64_t count) const {
        if (at > size || count > size - at) throw std::runtime_error(kDamaged);
        std::string out(size_t(count), '\0');
        const std::lock_guard lock(mutex);
        file.clear();
        file.seekg(std::streamoff(at));
        if (count && !file.read(out.data(), std::streamsize(count))) throw std::runtime_error("No se puede leer el archivo de Alembic");
        return out;
    }
    uint64_t number(uint64_t at) const { return ByteReader(bytes(at, 8)).read<uint64_t>(); }

    std::string data(uint64_t at) const {
        if (!(at & kIsData)) throw std::runtime_error(kDamaged);
        at &= ~kIsData;
        return at ? bytes(at + 8, number(at)) : std::string();
    }
    std::vector<uint64_t> group(uint64_t at) const {
        if (at & kIsData) throw std::runtime_error(kDamaged);
        if (at == 0) return {};
        const uint64_t count = number(at);
        if (count > size / 8) throw std::runtime_error(kDamaged);
        std::vector<uint64_t> out(size_t(count), 0);
        const std::string raw = bytes(at + 8, count * 8);
        if (count) std::memcpy(out.data(), raw.data(), raw.size());
        return out;
    }

    void count(int depth) {
        if (++parsed > 5'000'000 || depth > 200) throw std::runtime_error(kDamaged);
    }

    const std::string& meta(size_t index) const {
        if (index >= metas.size()) throw std::runtime_error(kDamaged);
        return metas[index];
    }

    void readProperties(uint64_t at, Property& into, int depth) {
        count(depth);
        const auto parts = group(at);
        if (parts.empty()) return;
        const std::string headers = data(parts.back());
        ByteReader in(headers);
        for (size_t k = 0; in.left(); ++k) {
            if (k + 1 >= parts.size()) throw std::runtime_error(kDamaged);
            count(depth);
            Property p;
            const auto info = in.read<uint32_t>();
            const auto value = [&]() -> uint32_t {
                const uint32_t hint = info >> 2 & 3;
                return hint == 0 ? in.read<uint8_t>() : hint == 1 ? in.read<uint16_t>() : in.read<uint32_t>();
            };
            p.kind = (info & 3) == 0 ? Property::Compound : (info & 3) == 1 ? Property::Scalar : Property::Array;
            if (p.kind != Property::Compound) {
                p.pod = int(info >> 4 & 15);
                p.extent = int(info >> 12 & 255);
                p.count = value();
                if (info & 0x200) p.first = value(), p.last = value();
                else if (!(info & 0x800)) p.first = 1, p.last = p.count ? p.count - 1 : 0;
                if (info & 0x100) p.times = value();
                if (p.times >= times.size() || p.last < p.first) throw std::runtime_error(kDamaged);
            }
            p.name = std::string(in.take(value()));
            const uint32_t m = info >> 20 & 255;
            p.meta = m == 255 ? std::string(in.take(value())) : meta(m);
            // Las notas que añade cada programa no hacen falta.
            if (p.kind == Property::Compound) {
                if (p.name != ".userProperties") readProperties(parts[k], p, depth + 1);
            } else {
                p.samples = group(parts[k]);
            }
            into.children.push_back(std::move(p));
        }
    }

    void readObject(uint64_t at, Object& into, int depth) {
        count(depth);
        const auto parts = group(at);
        if (parts.empty()) return;
        if (parts.size() < 2) throw std::runtime_error(kDamaged);
        readProperties(parts[0], into.properties, depth);
        const std::string headers = data(parts.back());
        if (headers.size() <= 32) return;
        ByteReader in(std::string_view(headers).substr(0, headers.size() - 32));  // al final va un resumen
        for (size_t k = 1; in.left(); ++k) {
            if (k + 1 >= parts.size()) throw std::runtime_error(kDamaged);
            Object child;
            child.name = std::string(in.take(in.read<uint32_t>()));
            const auto m = in.read<uint8_t>();
            child.meta = m == 255 ? std::string(in.take(in.read<uint32_t>())) : meta(m);
            readObject(parts[k], child, depth + 1);
            into.children.push_back(std::move(child));
        }
    }

    void open(const std::filesystem::path& path) {
        file.open(path, std::ios::binary);
        if (!file) throw std::runtime_error("No se puede abrir " + toUtf8(path));
        file.seekg(0, std::ios::end);
        size = uint64_t(file.tellg());
        const std::string head = bytes(0, std::min<uint64_t>(size, 16));
        if (head.starts_with("\x89HDF")) throw std::runtime_error("Es un Alembic antiguo, de los que se guardaban en HDF5. Ábrelo en Blender o Maya y vuelve a exportarlo");
        if (head.size() < 16 || !head.starts_with("Ogawa")) throw std::runtime_error("No es un archivo de Alembic");
        if (head[5] != '\xff') throw std::runtime_error("El archivo de Alembic se quedó a medio guardar");
        const auto parts = group(number(8));
        if (parts.size() < 6) throw std::runtime_error(kDamaged);
        const std::string sampling = data(parts[4]);
        for (ByteReader in(sampling); in.left();) {
            in.read<uint32_t>();
            Times t;
            t.step = in.read<double>();
            t.samples.resize(0);
            const auto n = in.read<uint32_t>();
            if (n == 0 || n > in.left() / 8) throw std::runtime_error(kDamaged);
            for (uint32_t i = 0; i < n; ++i) t.samples.push_back(in.read<double>());
            times.push_back(std::move(t));
        }
        if (times.empty()) times.emplace_back();
        const std::string known = data(parts[5]);
        for (ByteReader in(known); in.left();) metas.emplace_back(in.take(in.read<uint8_t>()));
        readObject(parts[2], root, 0);
        measure(root);
        if (!moves) end = start;
    }

    // --- Tiempo

    void measure(const Property& p) {
        for (const Property& c : p.children) measure(c);
        if (p.kind == Property::Compound || p.last == 0 || p.count < 2) return;
        const double a = times[p.times].at(0), b = times[p.times].at(p.count - 1);
        if (!std::isfinite(a) || !std::isfinite(b)) throw std::runtime_error(kDamaged);
        start = moves ? std::min(start, a) : a;
        end = moves ? std::max(end, b) : b;
        moves = true;
    }
    void measure(const Object& o) {
        measure(o.properties);
        for (const Object& c : o.children) measure(c);
    }

    Between between(const Property& p, double seconds) const {
        if (p.count < 2 || p.last == 0) return {};
        const Times& t = times[p.times];
        uint32_t low = 0, high = p.count - 1;
        const double margin = 1e-5;  // lo que baila un número al pasar de fotogramas a segundos
        while (low < high) {
            const uint32_t middle = low + (high - low + 1) / 2;
            if (t.at(middle) <= seconds + margin) low = middle;
            else high = middle - 1;
        }
        Between out{low, low, 0};
        if (low + 1 < p.count) {
            const double a = t.at(low), b = t.at(low + 1);
            if (b > a && seconds > a + margin) out = {low, low + 1, std::min(1., (seconds - a) / (b - a))};
        }
        return out;
    }

    // --- Valores

    template <class T>
    std::vector<T> values(const Property& p, uint32_t sample) const {
        if (p.count == 0) return {};
        // Las listas llevan dos bloques: los datos y su tamaño.
        const size_t k = p.stored(sample) * (p.kind == Property::Array ? 2 : 1);
        if (k >= p.samples.size() || !podSize(p.pod)) throw std::runtime_error(kDamaged);
        const std::string raw = data(p.samples[k]);
        if (raw.size() < 16) return {};  // delante va un resumen de 16 letras
        return numbers<T>(std::string_view(raw).substr(16), p.pod);
    }
    bool sameData(const Property& p, uint32_t a, uint32_t b) const {
        if (p.stored(a) == p.stored(b)) return true;
        const size_t step = p.kind == Property::Array ? 2 : 1, i = p.stored(a) * step, j = p.stored(b) * step;
        if (i >= p.samples.size() || j >= p.samples.size()) return false;
        if (p.samples[i] == p.samples[j]) return true;
        const std::string x = data(p.samples[i]), y = data(p.samples[j]);
        return x == y;
    }
    template <class T>
    std::vector<T> valuesAt(const Property* p, double seconds) const {
        return p ? values<T>(*p, between(*p, seconds).a) : std::vector<T>();
    }
    /// Pasa poco a poco de un valor guardado al siguiente.
    template <class T>
    std::vector<T> blended(const Property& p, double seconds, bool allowed) const {
        const Between w = between(p, seconds);
        std::vector<T> a = values<T>(p, w.a);
        if (!allowed || w.mix <= 0 || p.stored(w.a) == p.stored(w.b)) return a;
        const std::vector<T> b = values<T>(p, w.b);
        if (a.size() == b.size())
            for (size_t i = 0; i < a.size(); ++i) a[i] = T(double(a[i]) + (double(b[i]) - double(a[i])) * w.mix);
        return a;
    }

    std::optional<Spread> spread(const Property* p, double seconds) const {
        if (!p) return {};
        Spread out;
        const Property* list = p;
        if (p->kind == Property::Compound) {
            list = p->child(".vals");
            if (const Property* index = p->child(".indices")) out.indices = valuesAt<uint32_t>(index, seconds);
        }
        if (!list || list->kind != Property::Array || list->extent < 1) return {};
        out.values = valuesAt<float>(list, seconds);
        out.extent = list->extent;
        if (out.values.empty()) return {};
        const auto scope = metaValue(p->meta, "geoScope");
        out.scope = scope == "fvr" ? Scope::Corner : scope == "uni" ? Scope::Face : scope == "vtx" || scope == "var" ? Scope::Point : Scope::Whole;
        return out;
    }

    // --- Escena

    struct View {
        double seconds;
        const std::function<void(std::string)>& warn;
        Geometry out;
        std::optional<SceneSettings> camera;
        std::set<std::string> skipped;
        int32_t piece = 0;
        int visited = 0;
    };

    std::optional<Eigen::Affine3d> transform(const Property& form, double seconds) const {
        const Property* codes = form.child(".ops");
        const Property* list = form.child(".vals");
        Eigen::Affine3d out = Eigen::Affine3d::Identity();
        if (!codes || !list) return out;
        const std::vector<double> v = blended<double>(*list, seconds, true);
        size_t at = 0;
        const auto take = [&](size_t n) {
            if (n > v.size() - at) throw std::runtime_error(kDamaged);
            at += n;
            return &v[at - n];
        };
        using Vec = Eigen::Vector3d;
        const auto turn = [](double degrees, const Vec& axis) { return Eigen::AngleAxisd(degrees * std::numbers::pi / 180, axis); };
        for (const uint8_t code : valuesAt<uint8_t>(codes, seconds)) switch (code >> 4) {
                case 0: out.scale(Vec(Eigen::Map<const Vec>(take(3)))); break;
                case 1: out.translate(Vec(Eigen::Map<const Vec>(take(3)))); break;
                case 2: {
                    const double* r = take(4);
                    const Vec axis(r[0], r[1], r[2]);
                    if (axis.norm() > 0) out.rotate(turn(r[3], axis.normalized()));
                    break;
                }
                case 3: {
                    // Por filas y con el desplazamiento abajo: traspuesta respecto a Eigen, que va por columnas.
                    const Eigen::Matrix4d m = Eigen::Map<const Eigen::Matrix4d>(take(16));
                    out = Eigen::Affine3d(Eigen::Matrix4d(out.matrix() * m));
                    break;
                }
                case 4: out.rotate(turn(*take(1), Vec::UnitX())); break;
                case 5: out.rotate(turn(*take(1), Vec::UnitY())); break;
                case 6: out.rotate(turn(*take(1), Vec::UnitZ())); break;
                default: throw std::runtime_error(kDamaged);
            }
        if (!out.matrix().allFinite()) throw std::runtime_error(kDamaged);
        return out;
    }

    static std::vector<Vec3> placed(const std::vector<float>& raw, const Eigen::Affine3d& world) {
        std::vector<Vec3> out(raw.size() / 3);
        for (size_t i = 0; i < out.size(); ++i) {
            const Eigen::Vector3d p(raw[3 * i], raw[3 * i + 1], raw[3 * i + 2]);
            out[i] = (world * p).cast<float>();
            if (!(out[i].cwiseAbs().array() < 1e18f).all()) throw std::runtime_error("El archivo tiene coordenadas imposibles");
        }
        return out;
    }

    void addMesh(const Property& geom, const Eigen::Affine3d& world, View& view) const {
        const Property *points = geom.child("P"), *corners = geom.child(".faceIndices"), *sizes = geom.child(".faceCounts");
        if (!points || !corners || !sizes) return;
        // Entre dos fotogramas con caras distintas no hay término medio.
        const Between w = between(*points, view.seconds), wc = between(*corners, view.seconds);
        const bool steady = sameData(*corners, wc.a, wc.b) && values<float>(*points, w.a).size() == values<float>(*points, w.b).size();
        std::vector<Vec3> positions = placed(blended<float>(*points, view.seconds, steady), world);
        const auto raw = valuesAt<int32_t>(corners, view.seconds), counts = valuesAt<int32_t>(sizes, view.seconds);
        std::vector<int32_t> starts{0}, vertices, source, face;  // `source`: esquina del archivo; `face`: cara
        size_t at = 0;
        // Alembic recorre las caras al revés; si el objeto está reflejado, vuelven a quedar del derecho.
        const bool mirrored = world.linear().determinant() < 0;
        for (size_t f = 0; f < counts.size(); ++f) {
            const auto n = size_t(std::max(counts[f], 0));
            if (n > raw.size() - at) throw std::runtime_error(kDamaged);
            if (n >= 3) {
                for (size_t k = 0; k < n; ++k) {
                    const size_t c = mirrored ? at + k : at + n - 1 - k;
                    if (raw[c] < 0 || size_t(raw[c]) >= positions.size()) throw std::runtime_error(kDamaged);
                    vertices.push_back(raw[c]);
                    source.push_back(int32_t(c));
                }
                starts.push_back(int32_t(vertices.size()));
                face.push_back(int32_t(f));
            }
            at += n;
        }
        if (vertices.size() > size_t(std::numeric_limits<int32_t>::max())) throw std::runtime_error("El archivo tiene demasiadas caras");
        const auto value = [&](const Spread& s, size_t f, size_t corner) {
            return s.at(s.scope == Scope::Corner ? size_t(source[corner]) : s.scope == Scope::Point ? size_t(vertices[corner]) : s.scope == Scope::Face ? size_t(face[f]) : 0);
        };
        std::vector<Vec2> uvs;
        if (const auto s = spread(geom.child("uv"), view.seconds); s && s->extent >= 2) {
            uvs.assign(vertices.size(), kNoUv);
            for (size_t f = 0; f < face.size(); ++f)
                for (auto c = size_t(starts[f]); c < size_t(starts[f + 1]); ++c)
                    if (const float* v = value(*s, f, c)) uvs[c] = Vec2(v[0], v[1]);
        }
        std::vector<Material> materials;
        std::vector<int32_t> ofFace;
        if (const auto s = colors(geom, view.seconds)) {
            std::map<std::array<float, 3>, int32_t> known;
            for (size_t f = 0; f < face.size(); ++f) {
                Vec3 sum = Vec3::Zero();
                for (auto c = size_t(starts[f]); c < size_t(starts[f + 1]); ++c)
                    if (const float* v = value(*s, f, c)) sum += Vec3(v[0], v[1], v[2]) / float(starts[f + 1] - starts[f]);
                if (!sum.allFinite()) sum = Vec3::Zero();
                const auto [it, isNew] = known.try_emplace({sum.x(), sum.y(), sum.z()}, int32_t(materials.size()));
                if (isNew) materials.emplace_back().color = toScreen(sum);
                ofFace.push_back(it->second);
            }
        }
        Geometry g = Geometry::fromPolygons(std::move(positions), std::move(starts), std::move(vertices));
        if (!materials.empty()) setMaterials(g, materials, ofFace);
        if (std::any_of(uvs.begin(), uvs.end(), [](const Vec2& uv) { return uv.allFinite(); })) setCornerUvs(g, uvs);
        append(std::move(g), view);
    }

    static Vec3 toScreen(const Vec3& linear) {
        // Lo contrario de toLinear().
        return linear.cwiseMax(0.f).cwiseMin(1.f).array().pow(1 / 2.2f);
    }

    std::optional<Spread> colors(const Property& geom, double seconds) const {
        const Property* extra = geom.child(".arbGeomParams");
        if (!extra) return {};
        for (const Property& p : extra->children)
            if (const auto what = metaValue(p.meta, "interpretation"); what == "rgb" || what == "rgba")
                if (auto s = spread(&p, seconds); s && s->extent >= 3) return s;
        return {};
    }

    void addPoints(const Property& geom, const Eigen::Affine3d& world, View& view) const {
        const Property* points = geom.child("P");
        if (!points) return;
        const Property* ids = geom.child(".pointIds");
        const Between w = between(*points, view.seconds);
        // Solo se sigue a cada partícula si son las mismas en los dos momentos.
        const bool steady = ids && sameData(*ids, std::min(w.a, ids->count ? ids->count - 1 : 0), std::min(w.b, ids->count ? ids->count - 1 : 0));
        Geometry g = Geometry::fromPoints(placed(blended<float>(*points, view.seconds, steady), world));
        const auto grow = float(std::cbrt(std::abs(world.linear().determinant())));
        if (const auto s = spread(geom.child(".widths"), view.seconds); s && g.pointCount()) {
            auto& sizes = g.points.edit<float>(attr::size);
            for (size_t i = 0; i < sizes.size(); ++i)
                if (const float* v = s->at(s->scope == Scope::Whole ? 0 : i)) sizes[i] = std::isfinite(*v) ? std::max(0.f, *v * grow) : 0.f;
        }
        if (const auto s = colors(geom, view.seconds); s && g.pointCount()) {
            auto& color = g.points.edit<Vec3>(attr::color);
            for (size_t i = 0; i < color.size(); ++i)
                if (const float* v = s->at(s->scope == Scope::Whole ? 0 : i)) color[i] = toScreen(Vec3(v[0], v[1], v[2]));
        }
        append(std::move(g), view);
    }

    static void append(Geometry g, View& view) {
        if (g.pointCount() == 0) return;
        auto& points = g.points.edit<int32_t>(attr::piece);
        std::fill(points.begin(), points.end(), view.piece);
        if (g.primCount()) {
            auto& faces = g.prims.edit<int32_t>(attr::piece);
            std::fill(faces.begin(), faces.end(), view.piece);
        }
        view.out.append(g);
    }

    void addCamera(const Property& geom, const Eigen::Affine3d& world, View& view) const {
        const Property* core = geom.child(".core");
        if (!core || view.camera) return;
        const std::vector<double> v = blended<double>(*core, view.seconds, true);
        if (v.size() < 4 || !(v[0] > 0) || !(v[1] > 0) || !(v[3] > 0)) return;  // distancia focal en milímetros y película en centímetros
        // Blender y Maya encajan la imagen a lo ancho de la película: en una
        // apaisada sobra alto. Se supone de 16:9, porque el archivo no lo dice.
        const double height = std::min(v[3], v[1] * 9 / 16) * 10;
        SceneSettings s;
        s.hasCamera = true;
        s.fov = float(std::clamp(2 * std::atan(height / (2 * v[0])) * 180 / std::numbers::pi, 1., 170.));
        s.camera = world.translation().cast<float>();
        const Vec3 ahead = -world.linear().col(2).normalized().cast<float>(), up = world.linear().col(1).normalized().cast<float>();
        const Vec3 side = ahead.cross(Vec3::UnitY());
        s.target = s.camera + ahead;
        if (side.norm() > 1e-4f) {
            const Vec3 right = side.normalized(), straight = right.cross(ahead);
            s.roll = std::atan2(up.dot(right), up.dot(straight)) * 180 / std::numbers::pi_v<float>;
        }
        if (s.camera.allFinite() && s.target.allFinite() && std::isfinite(s.roll)) view.camera = s;
    }

    void visit(const Object& o, const Eigen::Affine3d& parent, View& view, int depth) const {
        if (depth > 200 || ++view.visited > 2'000'000) throw std::runtime_error(kDamaged);
        if (const Property* visible = o.properties.child("visible")) {
            const auto v = valuesAt<int>(visible, view.seconds);
            if (!v.empty() && v[0] == 0) return;
        }
        Eigen::Affine3d world = parent;
        if (const Property* form = o.properties.child(".xform")) {
            const auto inherits = valuesAt<int>(form->child(".inherits"), view.seconds);
            if (!inherits.empty() && !inherits[0]) world.setIdentity();
            world = world * *transform(*form, view.seconds);
        }
        if (const Property* geom = o.properties.child(".geom")) {
            const auto schema = metaValue(geom->meta.empty() ? o.meta : geom->meta, "schema");
            const auto is = [&](const char* name) { return schema.starts_with(std::string("AbcGeom_") + name); };
            if (is("PolyMesh") || is("SubD")) addMesh(*geom, world, view), ++view.piece;
            else if (is("Points")) addPoints(*geom, world, view), ++view.piece;
            else if (is("Camera")) addCamera(*geom, world, view);
            else if (is("Curve")) view.skipped.insert("curvas");
            else if (is("NuPatch")) view.skipped.insert("superficies NURBS");
        }
        if (o.properties.child(".instanceSource")) view.skipped.insert("copias enlazadas");
        for (const Object& c : o.children) visit(c, world, view, depth + 1);
    }
};

AbcFile::AbcFile(const std::filesystem::path& path) : impl_(std::make_unique<Impl>()) { impl_->open(path); }
AbcFile::~AbcFile() = default;
double AbcFile::start() const { return impl_->start; }
double AbcFile::end() const { return impl_->end; }

Geometry AbcFile::at(double seconds, const std::function<void(std::string)>& warn) const {
    Impl::View view{seconds, warn, {}, {}, {}, 0, 0};
    impl_->visit(impl_->root, Eigen::Affine3d::Identity(), view, 0);
    for (const auto& what : view.skipped) warn("El archivo trae " + what + ", que no se leen");
    if (view.camera) {
        // Mira hacia el centro de lo que hay delante, que es lo que saldrá enfocado.
        SceneSettings& s = *view.camera;
        const Vec3 ahead = s.target - s.camera;
        if (view.out.pointCount()) s.target = s.camera + ahead * std::max(0.1f, ahead.dot(view.out.bounds().center() - s.camera));
        s.store(view.out);
    }
    return std::move(view.out);
}

}  // namespace ff::formats
