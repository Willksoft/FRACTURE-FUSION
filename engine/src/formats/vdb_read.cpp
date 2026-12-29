// Lector de OpenVDB sin su biblioteca. Entiende lo que guardan Houdini, Blender
// y Embergen: rejillas de números en árbol 5-4-3, sueltas o comprimidas con
// ZIP o con Blosc y LZ4, de la versión 222 del formato en adelante.
#include "formats/formats.h"

#include "ff/volume.h"
#include "lz4.h"

#include <Eigen/Core>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <type_traits>

namespace ff::formats {
namespace {

constexpr int64_t kMostCells = 100'000'000;  ///< De la rejilla que se guarda en memoria.

std::runtime_error damaged() { return std::runtime_error("El archivo VDB está cortado o dañado"); }

class Reader {
public:
    explicit Reader(std::string_view bytes) : bytes_(bytes) {}
    std::string_view take(uint64_t n) {
        if (n > bytes_.size() - at_) throw damaged();
        const auto out = bytes_.substr(at_, size_t(n));
        at_ += size_t(n);
        return out;
    }
    template <class T>
    T get() {
        T v;
        std::memcpy(&v, take(sizeof v).data(), sizeof v);
        return v;
    }
    std::string text() { return std::string(take(get<uint32_t>())); }
    void seek(int64_t at) {
        if (at < 0 || uint64_t(at) > bytes_.size()) throw damaged();
        at_ = size_t(at);
    }

private:
    std::string_view bytes_;
    size_t at_ = 0;
};

template <int kBits>
struct Mask {
    static constexpr size_t kSize = size_t(1) << (3 * kBits);
    std::array<uint64_t, kSize / 64> words{};
    void read(Reader& r) {
        for (uint64_t& w : words) w = r.get<uint64_t>();
    }
    bool on(size_t i) const { return words[i >> 6] >> (i & 63) & 1; }
    size_t count() const {
        size_t n = 0;
        for (size_t i = 0; i < kSize; ++i) n += on(i);
        return n;
    }
};

enum Compression : uint32_t { kZip = 1, kOnlyActive = 2, kBlosc = 4 };

/// Paquete de Blosc: bloques LZ4 con los octetos de cada número separados.
std::string unblosc(std::string_view in, size_t size) {
    Reader r(in);
    r.take(2);
    const auto flags = r.get<uint8_t>();
    const size_t width = r.get<uint8_t>(), total = r.get<uint32_t>(), block = r.get<uint32_t>();
    r.take(4);
    if (total != size) throw damaged();
    if (flags & 2) return std::string(r.take(total));
    if (flags >> 5 != 1) throw std::runtime_error("El archivo VDB usa una compresión que no se conoce. Guárdalo con Blosc y LZ4, con ZIP o sin comprimir");
    if (flags & 4) throw std::runtime_error("El archivo VDB usa una compresión que no se conoce");
    if (block == 0 || width == 0) throw damaged();
    const size_t blocks = (total + block - 1) / block;
    std::vector<int32_t> starts;
    for (size_t i = 0; i < blocks; ++i) starts.push_back(r.get<int32_t>());
    std::string out;
    out.reserve(total);
    for (size_t i = 0; i < blocks; ++i) {
        const size_t length = std::min(block, total - i * block);
        // Un bloque entero puede ir partido en uno por cada octeto del número.
        const bool split = !(flags & 16) && width <= 16 && block / width >= 128 && length == block;
        const size_t parts = split ? width : 1, each = length / parts;
        std::string piece;
        r.seek(starts[i]);
        for (size_t k = 0; k < parts; ++k) {
            const auto packed = r.get<int32_t>();
            if (packed < 0) throw damaged();
            const auto data = r.take(uint64_t(packed));
            piece += size_t(packed) == each ? std::string(data) : lz4Block(data, each);
        }
        if (piece.size() != length) throw damaged();
        if ((flags & 1) && width > 1) {
            std::string plain = piece;
            const size_t count = length / width;
            for (size_t b = 0; b < width; ++b)
                for (size_t k = 0; k < count; ++k) plain[k * width + b] = piece[b * count + k];
            piece = std::move(plain);
        }
        out += piece;
    }
    return out;
}

std::string unzip(std::string_view in, size_t size) {
    std::string out(size, '\0');
    const int got = stbi_zlib_decode_buffer(out.data(), int(size), in.data(), int(in.size()));
    if (got < 0 || size_t(got) != size) throw damaged();
    return out;
}

/// Una rejilla: lo encendido se entrega por cubos, sin guardar el árbol.
template <class T>
class Tree {
public:
    /// fn(x, y, z, lado, valor) por cada celda o cubo encendido.
    using Visit = std::function<void(const std::array<int, 3>&, int, float)>;

    Tree(Reader& r, uint32_t compression, bool half) : r_(r), compression_(compression), half_(half) {}

    void read(const Visit& visit) {
        r_.get<int32_t>();  // número de juegos de valores: siempre 1
        background_ = r_.get<T>();
        const auto tiles = r_.get<uint32_t>(), children = r_.get<uint32_t>();
        for (uint32_t i = 0; i < tiles; ++i) {
            const auto at = corner();
            const T value = r_.get<T>();
            if (r_.get<uint8_t>()) visit(at, 4096, float(value));
        }
        std::vector<std::array<int, 3>> leaves;
        for (uint32_t i = 0; i < children; ++i) {
            const auto top = corner();
            const auto big = node<5>(top, 128, visit);
            for (const auto& a : big)
                for (const auto& b : node<4>(a, 8, visit)) {
                    r_.take(64);  // qué celdas están encendidas; se repite con los valores
                    leaves.push_back(b);
                }
        }
        for (const auto& leaf : leaves) {
            Mask<3> on;
            on.read(r_);
            const std::vector<T> values = this->values<3>(on);
            for (size_t i = 0; i < 512; ++i)
                if (on.on(i)) visit(place(leaf, i, 3, 1), 1, float(values[i]));
        }
    }

private:
    std::array<int, 3> corner() {
        std::array<int, 3> at;
        for (int& v : at) {
            v = r_.get<int32_t>();
            if (std::abs(int64_t(v)) > (1 << 28)) throw damaged();
        }
        return at;
    }
    static std::array<int, 3> place(const std::array<int, 3>& at, size_t i, int bits, int side) {
        const size_t low = (size_t(1) << bits) - 1;
        return {at[0] + int(i >> (2 * bits)) * side, at[1] + int(i >> bits & low) * side, at[2] + int(i & low) * side};
    }

    /// Lee un cubo de cubos y devuelve dónde empiezan los que siguen por dentro.
    template <int kBits>
    std::vector<std::array<int, 3>> node(const std::array<int, 3>& at, int side, const Visit& visit) {
        Mask<kBits> children, on;
        children.read(r_);
        on.read(r_);
        const std::vector<T> values = this->values<kBits>(on);
        std::vector<std::array<int, 3>> out;
        for (size_t i = 0; i < Mask<kBits>::kSize; ++i) {
            if (children.on(i)) out.push_back(place(at, i, kBits, side));
            else if (on.on(i)) visit(place(at, i, kBits, side), side, float(values[i]));
        }
        return out;
    }

    /// Los de las celdas apagadas no hacen falta: se dejan a cero.
    template <int kBits>
    std::vector<T> values(const Mask<kBits>& on) {
        constexpr size_t kAll = Mask<kBits>::kSize;
        const auto kind = r_.get<int8_t>();
        if (kind < 0 || kind > 6) throw damaged();
        if (kind == 2 || kind == 4 || kind == 5) r_.get<T>();
        if (kind == 5) r_.get<T>();
        if (kind >= 3 && kind <= 5) Mask<kBits>().read(r_);
        const bool packed = (compression_ & kOnlyActive) && kind != 6;
        const std::vector<T> some = numbers(packed ? on.count() : kAll);
        if (some.size() == kAll) return some;
        std::vector<T> out(kAll, T(0));
        for (size_t i = 0, k = 0; i < kAll; ++i)
            if (on.on(i)) out[i] = some[k++];
        return out;
    }

    std::vector<T> numbers(size_t count) {
        std::vector<T> out(count);
        const size_t each = half_ ? 2 : sizeof(T), size = count * each;
        if (count == 0 && half_) return out;
        std::string unpacked;
        std::string_view data;
        if (compression_ & (kZip | kBlosc)) {
            const auto length = r_.get<int64_t>();
            if (length <= 0) {
                // No se dejaba comprimir.
                if (length < -int64_t(size) || uint64_t(-length) != size) throw damaged();
                data = r_.take(size);
            } else {
                const auto in = r_.take(uint64_t(length));
                unpacked = compression_ & kBlosc ? unblosc(in, size) : unzip(in, size);
                data = unpacked;
            }
        } else {
            data = r_.take(size);
        }
        if (half_) {
            for (size_t i = 0; i < count; ++i) {
                Eigen::half h;
                std::memcpy(&h, data.data() + 2 * i, 2);
                out[i] = T(float(h));
            }
        } else if (size) {
            std::memcpy(out.data(), data.data(), size);
        }
        return out;
    }

    Reader& r_;
    uint32_t compression_;
    bool half_;
    T background_{};
};

struct Entry {
    std::string name, type;
    int64_t at = 0;
    bool shared = false;  ///< Usa el árbol de otra rejilla.
};

struct Place {
    double side = 0;
    Vec3d origin = Vec3d::Zero();  ///< Centro de la celda (0, 0, 0).
    bool tilted = false;
};

Place readPlacement(Reader& r) {
    const std::string kind = r.text();
    const auto vector = [&] {
        const auto x = r.get<double>(), y = r.get<double>(), z = r.get<double>();
        return Vec3d(x, y, z);
    };
    Place p;
    Vec3d sides = Vec3d::Ones();
    if (kind == "UniformScaleMap" || kind == "ScaleMap" || kind == "UniformScaleTranslateMap" || kind == "ScaleTranslateMap") {
        if (kind.ends_with("TranslateMap")) p.origin = vector();
        vector();
        sides = vector();
        for (int i = 0; i < 3; ++i) vector();
    } else if (kind == "TranslationMap") {
        p.origin = vector();
    } else if (kind == "AffineMap") {
        Eigen::Matrix4d m;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) m(i, j) = r.get<double>();
        // Los puntos multiplican por la izquierda: cada fila es adónde va un eje.
        for (int i = 0; i < 3; ++i) sides[i] = m.row(i).head<3>().norm();
        p.origin = m.row(3).head<3>().transpose();
        for (int i = 0; i < 3; ++i) p.tilted |= std::abs(m(i, i) - sides[i]) > 1e-4 * sides[i];
    } else {
        throw std::runtime_error("El humo está dentro de una forma que no se sabe leer (" + kind + ")");
    }
    sides = sides.cwiseAbs();
    p.side = std::cbrt(sides.prod());
    if (!(p.side > 1e-9 && p.side < 1e9) || !p.origin.allFinite()) throw damaged();
    p.tilted |= (sides.maxCoeff() - sides.minCoeff()) > 1e-3 * sides.maxCoeff();
    return p;
}

struct Box {
    std::array<int64_t, 3> lo{INT64_MAX, INT64_MAX, INT64_MAX}, hi{INT64_MIN, INT64_MIN, INT64_MIN};
};

}  // namespace

Geometry readVdb(std::string_view bytes, const VdbOptions& options, const std::function<void(std::string)>& warn) {
    Reader r(bytes);
    if (bytes.size() < 60 || r.get<int64_t>() != 0x56444220) throw std::runtime_error("No es un archivo VDB");
    const auto version = r.get<uint32_t>();
    if (version < 222) throw std::runtime_error("El archivo VDB es de una versión muy antigua. Vuelve a guardarlo con un programa actual");
    r.take(8);
    if (!r.get<uint8_t>()) throw std::runtime_error("Al archivo VDB le falta el índice");
    r.take(36);
    const auto skipNotes = [&] {
        for (auto n = r.get<uint32_t>(); n > 0; --n) {
            r.text();
            r.text();
            r.text();
        }
    };
    skipNotes();
    const auto count = r.get<int32_t>();
    if (count < 0 || count > 10000) throw damaged();
    std::vector<Entry> entries;
    for (int32_t i = 0; i < count; ++i) {
        Entry e;
        e.name = r.text();
        e.name = e.name.substr(0, e.name.find('\x1e'));  // lo que sigue distingue las repetidas
        e.type = r.text();
        e.shared = !r.text().empty();
        e.at = r.get<int64_t>();
        r.get<int64_t>();
        const auto end = r.get<int64_t>();
        entries.push_back(e);
        r.seek(end);
    }

    const auto readable = [](const Entry& e) { return !e.shared && (e.type.starts_with("Tree_float_5_4_3") || e.type.starts_with("Tree_double_5_4_3")); };
    const auto pick = [&](const std::string& wanted, std::initializer_list<std::string_view> usual) -> const Entry* {
        for (const Entry& e : entries)
            if (!wanted.empty() && e.name == wanted) return &e;
        if (!wanted.empty()) {
            std::string all;
            for (const Entry& e : entries) all += (all.empty() ? "" : ", ") + e.name;
            throw std::runtime_error("No hay ninguna rejilla «" + wanted + "». Las que trae son: " + all);
        }
        for (std::string_view name : usual)
            for (const Entry& e : entries)
                if (e.name == name && readable(e)) return &e;
        return nullptr;
    };
    const Entry* flame = pick(options.heat, {"flame", "flames", "temperature", "heat", "fire"});
    const Entry* smoke = pick(options.density, {"density", "smoke"});
    if (!smoke && !flame) {
        for (const Entry& e : entries)
            if (!smoke && readable(e)) smoke = &e;
        if (!smoke) throw std::runtime_error(entries.empty() ? "El archivo VDB está vacío" : "El archivo VDB no trae humo que se sepa leer");
    }
    for (const Entry* e : {smoke, flame})
        if (e && !readable(*e)) throw std::runtime_error("La rejilla «" + e->name + "» no es de humo (" + e->type + ")");

    Place placement;
    bool surface = false;
    const auto visit = [&](const Entry& e, const auto& fn) {
        r.seek(e.at);
        const auto compression = r.get<uint32_t>();
        surface = false;
        for (auto n = r.get<uint32_t>(); n > 0; --n) {
            const std::string name = r.text();
            r.text();
            if (r.text() == "level set" && name == "class") surface = true;
        }
        const Place p = readPlacement(r);
        const bool half = e.type.ends_with("_HalfFloat");
        if (e.type.starts_with("Tree_double")) Tree<double>(r, compression, half).read(fn);
        else Tree<float>(r, compression, half).read(fn);
        return p;
    };
    // De los ejes del archivo a los nuestros, en celdas: girar es cambiarlos de sitio.
    const auto turned = [&](const std::array<int, 3>& at, int side) {
        return options.zUp ? std::array<int64_t, 3>{at[0], at[2], -int64_t(at[1]) - side + 1} : std::array<int64_t, 3>{at[0], at[1], at[2]};
    };

    // Primero se mide, para reservar solo lo que ocupa.
    Box box;
    float densest = 0, hottest = 0;
    const auto measure = [&](const Entry& e, float& most) {
        return visit(e, [&](const std::array<int, 3>& at, int side, float v) {
            if (!(v > 0) || !std::isfinite(v)) return;
            most = std::max(most, v);
            const auto lo = turned(at, side);
            for (size_t k = 0; k < 3; ++k) box.lo[k] = std::min(box.lo[k], lo[k]), box.hi[k] = std::max(box.hi[k], lo[k] + side);
        });
    };
    if (smoke) placement = measure(*smoke, densest);
    if (surface) throw std::runtime_error("La rejilla «" + smoke->name + "» es una superficie, no humo");
    if (flame) {
        const Place p = measure(*flame, hottest);
        if (!smoke) placement = p;
        else if (std::abs(p.side - placement.side) > 1e-4 * p.side || (p.origin - placement.origin).norm() > 1e-3 * p.side) {
            // Con otra medida habría que rehacerla entera; el humo es lo principal.
            warn("La rejilla «" + flame->name + "» no coincide con la del humo y no se usa");
            flame = nullptr;
            box = {};
            measure(*smoke, densest);
        }
    }
    if (placement.tilted) warn("El humo venía girado o estirado y se ha puesto recto");
    Geometry g;
    if (box.lo[0] > box.hi[0]) return g;

    int64_t shrink = 1;
    const auto cells = [&] {
        int64_t n = 1;
        for (size_t k = 0; k < 3; ++k) {
            const int64_t length = (box.hi[k] - box.lo[k] + shrink - 1) / shrink;
            if (length > kMostCells / n) return kMostCells + 1;
            n *= length;
        }
        return n;
    };
    while (cells() > kMostCells) ++shrink;
    if (shrink > 1) warn("El humo es muy grande: se usa una celda de cada " + std::to_string(shrink) + " por lado");

    auto v = std::make_shared<Volume>();
    for (size_t k = 0; k < 3; ++k) v->size[k] = int((box.hi[k] - box.lo[k] + shrink - 1) / shrink);
    const auto total = size_t(cells());
    v->density.assign(total, 0);
    v->heat.assign(total, 0);
    v->densityScale = std::max(densest * float(options.thickness), 1e-9f);
    v->opacity = float(options.opacity);
    v->color = options.color;
    const double scale = options.scale;
    v->voxel = float(placement.side * double(shrink) * scale);
    // El origen es la esquina de la primera celda, y el archivo da los centros.
    const Vec3d center = options.zUp ? Vec3d(placement.origin.x(), placement.origin.z(), -placement.origin.y()) : placement.origin;
    v->origin = ((center + (Vec3d(double(box.lo[0]), double(box.lo[1]), double(box.lo[2])) - Vec3d::Constant(0.5)) * placement.side) * scale).cast<float>();

    // Al reducir, cada celda es la media de las que junta.
    const auto fill = [&](const Entry& e, float most, const auto& store) {
        std::vector<float> sums(shrink > 1 ? total : 0, 0.f);
        int64_t budget = 4 * kMostCells;
        const float part = 1.f / float(shrink * shrink * shrink);
        visit(e, [&](const std::array<int, 3>& at, int side, float value) {
            if (!(value > 0) || !std::isfinite(value)) return;
            std::array<int64_t, 3> lo = turned(at, side), first, last;
            int64_t cost = 1;
            for (size_t k = 0; k < 3; ++k) {
                lo[k] -= box.lo[k];
                first[k] = lo[k] / shrink;
                last[k] = (lo[k] + side - 1) / shrink;
                cost *= last[k] - first[k] + 1;
            }
            if ((budget -= cost) < 0) throw damaged();  // cubos encendidos unos encima de otros
            // Celdas del cubo que caen en cada celda reducida.
            const auto inside = [&](size_t k, int64_t i) { return float(std::min(lo[k] + side, (i + 1) * shrink) - std::max(lo[k], i * shrink)); };
            for (int64_t z = first[2]; z <= last[2]; ++z)
                for (int64_t y = first[1]; y <= last[1]; ++y)
                    for (int64_t x = first[0]; x <= last[0]; ++x) {
                        const size_t n = v->index(int(x), int(y), int(z));
                        if (shrink > 1) sums[n] += value / most * part * inside(0, x) * inside(1, y) * inside(2, z);
                        else store(n, value / most);
                    }
        });
        for (size_t n = 0; n < sums.size(); ++n) store(n, sums[n]);
    };
    const auto whole = [](float value, float most) { return std::lround(std::clamp(value, 0.f, 1.f) * most); };
    if (smoke && densest > 0) fill(*smoke, densest, [&](size_t n, float value) { v->density[n] = uint16_t(whole(value, 65535)); });
    // Las llamas van de 0 a 1; una temperatura, en cualquier escala, se reparte hasta su máximo.
    if (flame && hottest > 0) {
        const float most = std::max(hottest, 1.f);
        fill(*flame, most, [&](size_t n, float value) { v->heat[n] = uint8_t(whole(value, 255)); });
    }
    g.volumes.push_back(std::move(v));
    return g;
}

}  // namespace ff::formats
