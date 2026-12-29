// USD binario (.usdc).
#include "formats/usd_layer.h"
#include "lz4.h"

#include <Eigen/Core>

#include <bit>
#include <algorithm>
#include <cmath>
#include <utility>

namespace ff::formats::usd {
namespace {

constexpr size_t kMostSpecs = 50'000'000;
constexpr size_t kMostWork = 1'000'000'000;
constexpr size_t kFewValues = 16;  ///< Las listas más cortas no se comprimen.

/// Clases de valor, con los números que usa el archivo.
enum Type : uint8_t {
    Bool = 1, UChar, Int, UInt, Int64, UInt64, Half, Float, Double, String, Token, AssetPath, Matrix2d, Matrix3d, Matrix4d,
    Quatd, Quatf, Quath, Vec2d, Vec2f, Vec2h, Vec2i, Vec3d, Vec3f, Vec3h, Vec3i, Vec4d, Vec4f, Vec4h, Vec4i,
    Dictionary, TokenListOp, StringListOp, PathListOp, ReferenceListOp, PathVector = 40, TokenVector, Specifier, Permission, Variability,
    VariantSelectionMap, TimeSamples, Payload, DoubleVector, LayerOffsetVector, StringVector, ValueBlock, Wrapped, PayloadListOp = 55, TimeCode, AnimationBlock = 60
};
enum SpecType : uint32_t { AttributeSpec = 1, PrimType = 6, RootSpec = 7, RelationshipSpec = 8, VariantSpec = 10, VariantSetSpec = 11 };

/// Descripción de un valor: su clase y dónde está, o el propio valor si cabe.
struct Rep {
    uint64_t bits = 0;
    bool array() const { return bits >> 63 & 1; }
    bool inlined() const { return bits >> 62 & 1; }
    bool packed() const { return bits >> 61 & 1; }
    bool edited() const { return bits >> 60 & 1; }
    Type type() const { return Type(bits >> 48 & 0xff); }
    uint64_t payload() const { return bits & ((uint64_t(1) << 48) - 1); }
};

[[noreturn]] void damaged() { throw CookError(kDamaged); }

/// Bloque comprimido, que puede venir en varios trozos. `size` es lo más que puede ocupar.
std::string unpack(std::string_view in, size_t size) {
    if (in.empty()) damaged();
    size = std::min(size, in.size() * 255);  // LZ4 no pasa de 255 letras por cada una
    ByteReader r(in);
    const auto chunks = r.read<uint8_t>();
    if (chunks == 0) return lz4Block(r.take(r.left()), size);
    std::string out;
    for (size_t i = 0; i < chunks; ++i) {
        const auto length = r.read<int32_t>();
        if (length < 0) damaged();
        out += lz4Block(r.take(size_t(length)), size - out.size());
    }
    return out;
}

template <class T>
std::vector<T> plain(ByteReader& in, size_t count) {
    if (count > in.left() / sizeof(T)) damaged();
    std::vector<T> out(count);
    const auto bytes = in.take(count * sizeof(T));
    if (count) std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}

/// Enteros guardados como diferencias, con dos bits que dicen cuánto ocupa cada una.
template <class T>
std::vector<T> packedInts(ByteReader& in, size_t count) {
    using U = std::make_unsigned_t<T>;
    using Small = std::conditional_t<sizeof(T) == 8, int16_t, int8_t>;
    using Medium = std::conditional_t<sizeof(T) == 8, int32_t, int16_t>;
    using Large = std::make_signed_t<T>;
    const auto size = in.read<uint64_t>();
    if (size > in.left()) damaged();
    const auto bytes = in.take(size_t(size));
    if (count == 0) return {};
    if (count > kMostValues || count / 1024 > bytes.size()) damaged();
    const std::string raw = unpack(bytes, sizeof(T) + (count * 2 + 7) / 8 + count * sizeof(T));
    ByteReader r(raw);
    const auto common = r.read<Large>();
    const auto codes = r.take((count * 2 + 7) / 8);
    std::vector<T> out(count);
    U last = 0;
    for (size_t i = 0; i < count; ++i) {
        switch (uint8_t(codes[i / 4]) >> (2 * (i % 4)) & 3) {
            case 0: last += U(common); break;
            case 1: last += U(r.read<Small>()); break;
            case 2: last += U(r.read<Medium>()); break;
            default: last += U(r.read<Large>());
        }
        out[i] = T(last);
    }
    return out;
}

float fromHalf(uint16_t h) { return Eigen::numext::bit_cast<Eigen::half>(h); }

class Crate : public Layer {
public:
    Crate(std::string_view bytes, std::shared_ptr<const void> owner) : bytes_(bytes), owner_(std::move(owner)) {
        ByteReader head(bytes_);
        if (head.take(8) != "PXR-USDC") throw CookError("El archivo no es un USD binario");
        const auto version = head.take(8);
        major_ = uint8_t(version[0]);
        minor_ = uint8_t(version[1]);
        if (major_ != 0) throw CookError("El archivo USD es de una versión más nueva que las que se pueden leer");
        if (minor_ < 4) throw CookError("El archivo USD es de una versión muy antigua. Guárdalo otra vez con un programa actual");
        ByteReader toc = from(head.read<uint64_t>());
        std::map<std::string, std::string_view> sections;
        for (auto n = toc.read<uint64_t>(); n > 0; --n) {
            std::string name(toc.take(16));
            name.resize(std::min(name.find('\0'), name.size()));
            const auto first = toc.read<uint64_t>(), size = toc.read<uint64_t>();
            if (first > bytes_.size() || size > bytes_.size() - first) damaged();
            sections[name] = bytes_.substr(size_t(first), size_t(size));
        }
        readTokens(sections["TOKENS"], sections["STRINGS"]);
        readFields(sections["FIELDS"], sections["FIELDSETS"]);
        readPaths(sections["PATHS"]);
        readSpecs(sections["SPECS"]);
    }

private:
    ByteReader from(uint64_t offset) const {
        if (offset > bytes_.size()) damaged();
        return ByteReader(bytes_.substr(size_t(offset)));
    }
    static size_t counted(ByteReader& in, size_t most = kMostSpecs) {
        const auto n = in.read<uint64_t>();
        if (n > most) damaged();
        return size_t(n);
    }

    // --- Tablas

    void readTokens(std::string_view section, std::string_view strings) {
        ByteReader in(section);
        const size_t count = counted(in);
        const auto size = in.read<uint64_t>(), packed = in.read<uint64_t>();
        if (packed > in.left()) damaged();
        letters_ = unpack(in.take(size_t(packed)), size_t(size));
        const std::string_view all = letters_;
        for (size_t at = 0; tokens_.size() < count;) {
            const size_t stop = all.find('\0', at);
            if (stop == std::string_view::npos) damaged();
            tokens_.push_back(all.substr(at, stop - at));
            at = stop + 1;
        }
        ByteReader more(strings);
        const size_t many = counted(more);
        strings_ = plain<uint32_t>(more, many);
    }

    std::string_view token(size_t i) const {
        if (i >= tokens_.size()) damaged();
        return tokens_[i];
    }
    std::string_view string(size_t i) const {
        if (i >= strings_.size()) damaged();
        return token(strings_[i]);
    }

    void readFields(std::string_view fields, std::string_view sets) {
        ByteReader in(fields);
        const size_t count = counted(in);
        fieldNames_ = packedInts<uint32_t>(in, count);
        const auto size = in.read<uint64_t>();
        if (size > in.left()) damaged();
        const std::string raw = count ? unpack(in.take(size_t(size)), count * 8) : std::string();
        ByteReader reps(raw);
        fieldReps_ = plain<uint64_t>(reps, count);
        ByteReader more(sets);
        const size_t many = counted(more);
        fieldSets_ = packedInts<uint32_t>(more, many);
    }

    /// Cada ruta apunta a la anterior, para no repetir el principio.
    struct Path {
        int64_t parent = -1;
        std::string_view name;
        enum class Kind : uint8_t { None, Root, Prim, Variant, Property, Other } kind = Kind::None;
        uint16_t depth = 0;
    };

    void readPaths(std::string_view section) {
        ByteReader in(section);
        paths_.resize(counted(in, std::min(kMostSpecs, section.size() * 1024)));
        const size_t count = counted(in);
        const auto index = packedInts<uint32_t>(in, count);
        const auto names = packedInts<int32_t>(in, count);
        const auto jumps = packedInts<int32_t>(in, count);
        std::vector<std::pair<size_t, int64_t>> pending{{0, -1}};
        std::vector<bool> seen(count, false);
        if (count == 0) damaged();
        while (!pending.empty()) {
            auto [at, parent] = pending.back();
            pending.pop_back();
            while (true) {
                if (at >= count || seen[at] || index[at] >= paths_.size()) damaged();
                seen[at] = true;
                Path& p = paths_[index[at]];
                if (p.kind != Path::Kind::None) damaged();
                if (parent < 0) p.kind = Path::Kind::Root;
                else {
                    const Path& up = paths_[size_t(parent)];
                    p.parent = parent;
                    p.name = token(size_t(std::abs(int64_t(names[at]))));
                    p.depth = uint16_t(up.depth + 1);
                    if (p.depth > 4 * kMostDepth) throw CookError("El archivo USD tiene demasiados objetos unos dentro de otros");
                    const bool below = up.kind == Path::Kind::Property || up.kind == Path::Kind::Other;
                    p.kind = below ? Path::Kind::Other : names[at] < 0 ? Path::Kind::Property : p.name.starts_with('{') ? Path::Kind::Variant : p.name.starts_with('[') || p.name.starts_with('.') ? Path::Kind::Other : Path::Kind::Prim;
                }
                const int64_t jump = jumps[at];
                const bool child = jump > 0 || jump == -1, sibling = jump >= 0;
                if (child && sibling) pending.push_back({at + size_t(jump), parent});
                if (child) parent = index[at];
                if (!child && !sibling) break;
                ++at;
            }
        }
    }

    /// Ruta sin variantes, como la escribiría el texto.
    std::string pathText(size_t i) const {
        if (i >= paths_.size() || paths_[i].kind == Path::Kind::None) damaged();
        std::vector<const Path*> chain;
        for (const Path* p = &paths_[i]; p->parent >= 0; p = &paths_[size_t(p->parent)]) chain.push_back(p);
        std::string out;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            if ((*it)->kind == Path::Kind::Variant) continue;
            if ((*it)->kind == Path::Kind::Prim) out += '/';
            else if ((*it)->kind == Path::Kind::Property) out += '.';
            out += (*it)->name;
        }
        return out.empty() ? "/" : out;
    }

    /// Objeto de una ruta, creándolo si hace falta. Nulo si no es de un objeto.
    PrimSpec* prim(int64_t i) {
        const Path& p = paths_[size_t(i)];
        if (p.kind == Path::Kind::Root) return &root;
        if (p.kind != Path::Kind::Prim && p.kind != Path::Kind::Variant) return nullptr;
        PrimSpec*& known = prims_[size_t(i)];
        if (known) return known;
        PrimSpec* up = prim(p.parent);
        if (!up) return nullptr;
        if (p.kind == Path::Kind::Prim) return known = &up->child(std::string(p.name));
        // «{grupo=elegida}», o «{grupo=}» para el grupo entero.
        const size_t mid = p.name.find('=');
        if (mid == std::string_view::npos || !p.name.ends_with('}')) damaged();
        const std::string set(p.name.substr(1, mid - 1)), name(p.name.substr(mid + 1, p.name.size() - mid - 2));
        if (name.empty()) return nullptr;
        auto& variant = up->editArcs().variants[set][name];
        if (!variant) variant = std::make_unique<PrimSpec>();
        return known = variant.get();
    }

    void readSpecs(std::string_view section) {
        ByteReader in(section);
        const size_t count = counted(in);
        const auto path = packedInts<uint32_t>(in, count);
        const auto fields = packedInts<uint32_t>(in, count);
        const auto types = packedInts<uint32_t>(in, count);
        prims_.assign(paths_.size(), nullptr);
        // Primero los objetos, en el orden que dice cada uno de sus hijos.
        for (size_t i = 0; i < count; ++i) {
            if (path[i] >= paths_.size() || paths_[path[i]].kind == Path::Kind::None) damaged();
            if (types[i] != PrimType && types[i] != RootSpec && types[i] != VariantSpec) continue;
            PrimSpec* p = prim(path[i]);
            if (!p) continue;
            eachField(fields[i], [&](std::string_view name, Rep rep) {
                if (types[i] == RootSpec && p == &root) layerField(name, rep);
                primField(*p, name, rep);
            });
        }
        for (size_t i = 0; i < count; ++i) {
            if (types[i] != AttributeSpec && types[i] != RelationshipSpec) continue;
            const Path& where = paths_[path[i]];
            if (where.kind != Path::Kind::Property) continue;
            PrimSpec* p = prim(where.parent);
            if (!p) continue;
            Property& a = p->properties[std::string(where.name)];
            a.link = types[i] == RelationshipSpec;
            eachField(fields[i], [&](std::string_view name, Rep rep) { propertyField(a, name, rep); });
        }
        samples_ = {};
        prims_ = {};
        paths_ = {};
        fieldNames_ = fieldSets_ = {};
        fieldReps_ = {};
    }

    /// Un archivo dañado puede pedir la misma lista enorme millones de veces.
    void spend(size_t amount) {
        if ((work_ += amount) > kMostWork) damaged();
    }

    template <class F>
    void eachField(size_t set, F&& each) {
        for (; set < fieldSets_.size() && fieldSets_[set] != ~uint32_t(0); ++set) {
            const size_t f = fieldSets_[set];
            spend(1);
            if (f >= fieldNames_.size()) damaged();
            each(token(fieldNames_[f]), Rep{fieldReps_[f]});
        }
    }

    // --- Datos de cada objeto

    void layerField(std::string_view name, Rep rep) {
        const auto number = [&]() -> std::optional<double> {
            const double v = value(rep)->number(0);
            return std::isfinite(v) ? std::optional(v) : std::nullopt;
        };
        if (name == "defaultPrim") defaultPrim = value(rep)->text();
        else if (name == "upAxis") upAxis = value(rep)->text();
        else if (name == "metersPerUnit") metersPerUnit = number();
        else if (name == "startTimeCode") firstCode = number();
        else if (name == "endTimeCode") lastCode = number();
        else if (name == "timeCodesPerSecond") codesPerSecond = number();
        else if (name == "framesPerSecond") framesPerSecond = number();
        else if (name == "subLayers") {
            const auto files = texts(rep);
            subLayers.resize(std::max(files.size(), subLayers.size()));
            for (size_t i = 0; i < files.size(); ++i) subLayers[i].file = files[i];
        } else if (name == "subLayerOffsets" && rep.type() == LayerOffsetVector) {
            ByteReader in = from(rep.payload());
            const size_t n = counted(in, in.left() / 16);
            if (subLayers.size() < n) subLayers.resize(n);
            for (size_t i = 0; i < n; ++i) subLayers[i].timing = timing(in);
        } else if (name == "layerRelocates") root.relocates = true;
    }

    static Timing timing(ByteReader& in) {
        Timing t;
        t.offset = in.read<double>();
        t.scale = in.read<double>();
        if (!std::isfinite(t.offset)) t.offset = 0;
        if (!std::isfinite(t.scale)) t.scale = 1;
        return t;
    }

    void primField(PrimSpec& p, std::string_view name, Rep rep) {
        if (name == "specifier") p.kind = rep.payload() == 0 ? PrimSpec::Kind::Def : rep.payload() == 2 ? PrimSpec::Kind::Class : PrimSpec::Kind::Over;
        else if (name == "typeName") p.type = value(rep)->text();
        else if (name == "active") p.active = value(rep)->number(0) != 0;
        else if (name == "instanceable") p.instanceable = value(rep)->number(0) != 0;
        else if (name == "clips") p.clips = true;
        else if (name == "primChildren") {
            // Los hijos se crean aquí para que queden en este orden.
            for (std::string& child : texts(rep))
                if (!child.empty()) p.child(child);
        } else if (name == "primOrder") p.reorder = texts(rep);
        else if (name == "references") references(rep, p.editArcs().references);
        else if (name == "payload") references(rep, p.editArcs().payloads);
        else if (name == "inheritPaths") paths(rep, p.editArcs().inherits);
        else if (name == "specializes") paths(rep, p.editArcs().specializes);
        else if (name == "variantSetNames") listOp<std::string>(rep, p.editArcs().variantSets, [this, rep](ByteReader& in) {
            const auto i = in.read<uint32_t>();
            return std::string(rep.type() == TokenListOp ? token(i) : string(i));
        });
        else if (name == "variantSelection" && rep.type() == VariantSelectionMap) {
            ByteReader in = from(rep.payload());
            for (size_t n = counted(in, in.left() / 8); n > 0; --n) {
                const auto set = string(in.read<uint32_t>());
                p.editArcs().selection[std::string(set)] = std::string(string(in.read<uint32_t>()));
            }
        }
    }

    void propertyField(Property& a, std::string_view name, Rep rep) {
        if (name == "typeName") a.type = value(rep)->text();
        else if (name == "interpolation") a.interpolation = value(rep)->text();
        else if (name == "colorSpace") a.colorSpace = value(rep)->text();
        else if (name == "elementSize") a.elementSize = int(std::clamp(value(rep)->number(0), 0., 1e6));
        else if (name == "bindMaterialAs") a.stronger = value(rep)->text() == "strongerThanDescendants";
        else if (name == "weight") a.weight = value(rep)->number(0);
        else if (name == "spline") a.spline = true;
        else if (name == "connectionPaths" || name == "targetPaths") paths(rep, a.editTargets());
        else if (name == "default") {
            if (rep.type() == Dictionary) return;
            // Las listas se quedan en el archivo hasta que hagan falta.
            if (rep.array() && rep.payload() && rep.bits) a.value.place = rep.bits;
            else a.value.ready = value(rep);
        } else if (name == "timeSamples" && rep.type() == TimeSamples) samples(rep, a);
    }

    void samples(Rep rep, Property& a) {
        // Lo que se mueve a la vez suele compartir los mismos valores.
        auto& known = samples_[rep.bits];
        if (known) {
            a.samples = known;
            return;
        }
        const auto jump = [&](uint64_t start) {
            const auto offset = from(start).read<int64_t>();
            const int64_t to = int64_t(start) + offset;
            if (offset < 0 || offset > int64_t(bytes_.size()) || to > int64_t(bytes_.size())) damaged();
            return size_t(to);
        };
        const size_t timesAt = jump(size_t(rep.payload()));
        const ValuePtr times = value(Rep{from(timesAt).read<uint64_t>()});
        const size_t valuesAt = jump(timesAt + 8);
        ByteReader reps = from(valuesAt);
        const size_t count = counted(reps, reps.left() / 8);
        if (times->size() != count) damaged();
        spend(count);
        known = a.samples = std::make_shared<std::vector<Sample>>(count);
        for (size_t i = 0; i < count; ++i) {
            Sample& s = (*a.samples)[i];
            s.time = times->number(i);
            const Rep each{reps.read<uint64_t>()};
            if (each.array() && each.payload()) s.value.place = each.bits;
            else s.value.ready = value(each);
            if (!std::isfinite(s.time)) damaged();
        }
        std::stable_sort(a.samples->begin(), a.samples->end(), [](const Sample& x, const Sample& y) { return x.time < y.time; });
    }

    template <class T, class F>
    void listOp(Rep rep, ListEdit<T>& edit, F&& item) {
        ByteReader in = from(rep.payload());
        const auto has = in.read<uint8_t>();
        edit.whole = has & 1;
        const auto read = [&](int bit, std::vector<T>& to) {
            if (!(has & bit)) return;
            for (size_t n = counted(in, in.left() / 4); n > 0; --n) to.push_back(item(in));
        };
        read(2, edit.items);
        read(4, edit.added);
        read(32, edit.prepended);
        read(64, edit.appended);
        read(8, edit.deleted);
        read(16, edit.ordered);
    }

    void paths(Rep rep, ListEdit<std::string>& edit) {
        const auto item = [&](ByteReader& in) {
            std::string p = pathText(in.read<uint32_t>());
            spend(p.size());
            return p;
        };
        if (rep.type() == PathListOp) return listOp<std::string>(rep, edit, item);
        if (rep.type() != PathVector) return;
        ByteReader in = from(rep.payload());
        edit.whole = true;
        for (size_t n = counted(in, in.left() / 4); n > 0; --n) edit.items.push_back(item(in));
    }

    void references(Rep rep, ListEdit<Reference>& edit) {
        const bool payload = rep.type() == Payload || rep.type() == PayloadListOp;
        const auto item = [&](ByteReader& in) {
            Reference r;
            r.file = string(in.read<uint32_t>());
            // Una ruta vacía es la del objeto por defecto.
            const auto path = in.read<uint32_t>();
            if (path < paths_.size() && paths_[path].kind != Path::Kind::None) r.prim = pathText(path);
            if (r.prim == "/") r.prim.clear();
            if (!payload || minor_ >= 8) r.timing = timing(in);
            if (!payload) skipDictionary(in);
            return r;
        };
        if (rep.type() == ReferenceListOp || rep.type() == PayloadListOp) return listOp<Reference>(rep, edit, item);
        if (rep.type() != Payload) return;
        ByteReader in = from(rep.payload());
        edit.whole = true;
        edit.items.push_back(item(in));
        if (edit.items[0].file.empty() && edit.items[0].prim.empty()) edit.items.clear();
    }

    void skipDictionary(ByteReader& in) const {
        for (size_t n = counted(in, in.left() / 12); n > 0; --n) {
            in.take(4);
            const auto offset = in.read<int64_t>();
            if (offset < 8 || uint64_t(offset) > in.left()) damaged();
            in.take(size_t(offset) - 8);
            in.take(8);
        }
    }

    // --- Valores

    ValuePtr fetch(uint64_t place) const override { return value(Rep{place}); }

    std::vector<std::string> texts(Rep rep) {
        auto out = value(rep)->texts();
        spend(out.size());
        return out;
    }

    ValuePtr value(Rep rep, int depth = 0) const {
        if (rep.edited()) throw CookError("El archivo USD cambia listas por partes, y eso no se puede leer. Guárdalo otra vez con todo incluido");
        auto out = std::make_shared<Value>();
        Value& v = *out;
        const Type type = rep.type();
        if (type == ValueBlock || type == AnimationBlock) return out;
        if (type == Wrapped) {
            if (depth > 8 || rep.inlined()) damaged();
            return value(Rep{from(rep.payload()).read<uint64_t>()}, depth + 1);
        }
        if (type == TokenVector || type == StringVector || type == DoubleVector) {
            v.array = true;
            ByteReader in = from(rep.payload());
            if (type == DoubleVector) {
                const size_t n = counted(in, in.left() / 8);
                v.data = plain<double>(in, n);
            } else textList(v, in, counted(in, in.left() / 4), type == StringVector);
            return out;
        }
        v.array = rep.array();
        v.quat = type >= Quatd && type <= Quath;
        switch (type) {
            case String: case Token: case AssetPath: texts(v, rep); break;
            case Bool: case UChar: numbers<uint8_t, int32_t>(v, rep, 1); break;
            case Int: numbers<int32_t, int32_t>(v, rep, 1); break;
            case UInt: numbers<uint32_t, double>(v, rep, 1); break;
            case Int64: numbers<int64_t, double>(v, rep, 1); break;
            case UInt64: numbers<uint64_t, double>(v, rep, 1); break;
            case Half: numbers<Eigen::half, float>(v, rep, 1); break;
            case Float: numbers<float, float>(v, rep, 1); break;
            case Double: case TimeCode: numbers<double, double>(v, rep, 1); break;
            case Matrix2d: numbers<double, double>(v, rep, 4); break;
            case Matrix3d: numbers<double, double>(v, rep, 9); break;
            case Matrix4d: numbers<double, double>(v, rep, 16); break;
            case Quatd: case Vec4d: numbers<double, double>(v, rep, 4); break;
            case Quatf: case Vec4f: numbers<float, float>(v, rep, 4); break;
            case Quath: case Vec4h: numbers<Eigen::half, float>(v, rep, 4); break;
            case Vec2d: numbers<double, double>(v, rep, 2); break;
            case Vec2f: numbers<float, float>(v, rep, 2); break;
            case Vec2h: numbers<Eigen::half, float>(v, rep, 2); break;
            case Vec2i: numbers<int32_t, int32_t>(v, rep, 2); break;
            case Vec3d: numbers<double, double>(v, rep, 3); break;
            case Vec3f: numbers<float, float>(v, rep, 3); break;
            case Vec3h: numbers<Eigen::half, float>(v, rep, 3); break;
            case Vec3i: numbers<int32_t, int32_t>(v, rep, 3); break;
            case Vec4i: numbers<int32_t, int32_t>(v, rep, 4); break;
            default: break;  // de otra clase: como si no hubiera valor
        }
        if (v.quat) {
            // En el archivo la parte real va la última.
            const auto turn = [](auto& list) {
                for (size_t i = 0; i + 4 <= list.size(); i += 4) std::rotate(&list[i], &list[i + 3], &list[i] + 4);
            };
            if (auto* f = std::get_if<std::vector<float>>(&v.data)) turn(*f);
            if (auto* d = std::get_if<std::vector<double>>(&v.data)) turn(*d);
        }
        return out;
    }

    size_t listSize(ByteReader& in) const {
        const uint64_t n = minor_ < 7 ? in.read<uint32_t>() : in.read<uint64_t>();
        if (n > kMostValues) damaged();
        return size_t(n);
    }
    ByteReader list(Rep rep) const {
        ByteReader in = from(rep.payload());
        if (minor_ < 5) in.take(4);  // cuántas dimensiones: siempre una
        return in;
    }

    void textList(Value& v, ByteReader& in, size_t count, bool strings) const {
        const auto index = plain<uint32_t>(in, count);
        std::vector<std::string> out;
        out.reserve(count);
        size_t letters = 0;
        for (uint32_t i : index) {
            out.emplace_back(strings ? string(i) : token(i));
            if ((letters += out.back().size()) > kMostText) damaged();
        }
        v.data = std::move(out);
    }

    void texts(Value& v, Rep rep) const {
        const bool strings = rep.type() == String;
        if (rep.array()) {
            v.data = std::vector<std::string>();
            if (!rep.payload()) return;
            ByteReader in = list(rep);
            const size_t n = listSize(in);
            return textList(v, in, n, strings);
        }
        const auto i = size_t(rep.inlined() ? rep.payload() & 0xffffffff : from(rep.payload()).read<uint32_t>());
        v.data = std::vector<std::string>{std::string(strings ? string(i) : token(i))};
    }

    template <class Raw, class Out>
    static std::vector<Out> convert(std::vector<Raw>&& raw) {
        if constexpr (std::is_same_v<Raw, Out>) return std::move(raw);
        else {
            std::vector<Out> out(raw.size());
            for (size_t i = 0; i < raw.size(); ++i) out[i] = Out(raw[i]);
            return out;
        }
    }
    template <class Raw>
    static std::vector<Raw> plainOf(ByteReader& in, size_t count) {
        if constexpr (std::is_same_v<Raw, Eigen::half>) {
            const auto bits = plain<uint16_t>(in, count);
            std::vector<Raw> out(count);
            for (size_t i = 0; i < count; ++i) out[i] = Eigen::numext::bit_cast<Eigen::half>(bits[i]);
            return out;
        } else return plain<Raw>(in, count);
    }

    template <class Raw, class Out>
    void numbers(Value& v, Rep rep, size_t width) const {
        v.width = width;
        if (rep.array()) {
            v.data = std::vector<Out>();
            if (!rep.payload()) return;
            ByteReader in = list(rep);
            const size_t count = listSize(in);
            if (count > kMostValues / width) damaged();
            constexpr bool whole = std::is_integral_v<Raw> && sizeof(Raw) >= 4;
            if (!rep.packed() || count < kFewValues || width != 1) v.data = convert<Raw, Out>(plainOf<Raw>(in, count * width));
            else if constexpr (whole) v.data = convert<Raw, Out>(packedInts<Raw>(in, count));
            else if constexpr (!std::is_integral_v<Raw>) {
                const char how = in.read<char>();
                if (how == 'i') v.data = convert<int32_t, Out>(packedInts<int32_t>(in, count));
                else if (how == 't') {
                    const size_t few = in.read<uint32_t>();
                    const auto table = plainOf<Raw>(in, few);
                    const auto index = packedInts<uint32_t>(in, count);
                    std::vector<Out> out(count);
                    for (size_t i = 0; i < count; ++i) {
                        if (index[i] >= table.size()) damaged();
                        out[i] = Out(table[index[i]]);
                    }
                    v.data = std::move(out);
                } else damaged();
            } else damaged();
            return;
        }
        std::vector<Out> out(width, Out(0));
        if (rep.inlined()) {
            const uint64_t bits = rep.payload();
            if (width > 1) {
                // Cada número en una letra; de una matriz, solo la diagonal.
                const size_t side = width == 9 ? 3 : 4;
                const bool matrix = rep.type() == Matrix2d || width > 4;
                const size_t n = rep.type() == Matrix2d ? 2 : matrix ? side : width;
                for (size_t k = 0; k < n; ++k) out[matrix ? k * (n + 1) : k] = Out(int8_t(bits >> (8 * k)));
            } else if constexpr (std::is_same_v<Raw, double>) out[0] = Out(std::bit_cast<float>(uint32_t(bits)));
            else if constexpr (std::is_same_v<Raw, float>) out[0] = Out(std::bit_cast<float>(uint32_t(bits)));
            else if constexpr (std::is_same_v<Raw, Eigen::half>) out[0] = Out(fromHalf(uint16_t(bits)));
            else if constexpr (std::is_unsigned_v<Raw>) out[0] = Out(sizeof(Raw) == 1 ? uint32_t(bits & 0xff) : uint32_t(bits));
            else out[0] = Out(int32_t(uint32_t(bits)));
        } else {
            ByteReader in = from(rep.payload());
            out = convert<Raw, Out>(plainOf<Raw>(in, width));
        }
        v.data = std::move(out);
    }

    std::string_view bytes_;
    std::shared_ptr<const void> owner_;
    int major_ = 0, minor_ = 0;
    std::string letters_;
    std::vector<std::string_view> tokens_;
    std::vector<uint32_t> strings_, fieldNames_, fieldSets_;
    std::vector<uint64_t> fieldReps_;
    std::vector<Path> paths_;
    std::vector<PrimSpec*> prims_;
    std::map<uint64_t, std::shared_ptr<std::vector<Sample>>> samples_;
    size_t work_ = 0;
};

}  // namespace

std::shared_ptr<Layer> readCrate(std::string_view bytes, std::shared_ptr<const void> owner) { return std::make_shared<Crate>(bytes, std::move(owner)); }

}  // namespace ff::formats::usd
