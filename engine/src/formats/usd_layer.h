#pragma once

#include "formats/formats.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

/// Lo que hay escrito en un archivo USD, sin combinarlo aún con otros.
namespace ff::formats::usd {

inline constexpr const char* kDamaged = "El archivo USD está dañado";
inline constexpr size_t kMostValues = 600'000'000;  ///< Números de una lista.
inline constexpr size_t kMostText = 64 << 20;       ///< Letras de una lista de textos.
inline constexpr int kMostDepth = 100;              ///< Objetos dentro de objetos.

/// Números o textos seguidos, `width` por elemento.
struct Value {
    std::variant<std::monostate, std::vector<float>, std::vector<double>, std::vector<int32_t>, std::vector<std::string>> data;
    size_t width = 1;
    bool array = false;
    bool quat = false;  ///< Giros, con la parte real delante.

    bool blocked() const { return data.index() == 0; }  ///< `None`: como si no hubiera valor.
    size_t size() const;                                ///< Números o textos en total.
    size_t count() const { return size() / width; }
    double number(size_t i) const;  ///< 0 si no es un número o no está.
    const std::vector<std::string>& texts() const;
    std::string text() const { return texts().empty() ? std::string() : texts()[0]; }
};
using ValuePtr = std::shared_ptr<const Value>;

/// Un valor que quizá sigue en el archivo, para no tener en memoria una animación entera.
struct Stored {
    ValuePtr ready;
    uint64_t place = 0;
    bool any() const { return ready || place; }
};
struct Sample {
    double time = 0;
    Stored value;
};

/// Lista que cada archivo puede cambiar solo en parte.
template <class T>
struct ListEdit {
    bool whole = false;  ///< `items` sustituye a todo lo anterior.
    std::vector<T> items, added, prepended, appended, deleted, ordered;

    void apply(std::vector<T>& to) const;
};

/// Un número por el que se multiplica el tiempo y otro que se le suma.
struct Timing {
    double offset = 0, scale = 1;
    Timing operator*(const Timing& inner) const { return {offset + scale * inner.offset, scale * inner.scale}; }
    double inside(double outer) const { return scale != 0 ? (outer - offset) / scale : outer; }
};

struct Reference {
    std::string file, prim;  ///< Sin archivo, es de este mismo.
    Timing timing;
    bool operator<(const Reference& o) const {
        return std::tie(file, prim, timing.offset, timing.scale) < std::tie(o.file, o.prim, o.timing.offset, o.timing.scale);
    }
};

struct Property {
    bool link = false;  ///< Es una relación, no un atributo.
    std::string type, interpolation, colorSpace;
    int elementSize = 0;
    double weight = std::numeric_limits<double>::quiet_NaN();  ///< De una forma intermedia.
    bool spline = false;
    bool stronger = false;  ///< Este material manda sobre los de los hijos.
    Stored value;
    std::shared_ptr<std::vector<Sample>> samples;
    std::unique_ptr<ListEdit<std::string>> targets;  ///< De una relación o de una conexión.

    ListEdit<std::string>& editTargets() {
        if (!targets) targets = std::make_unique<ListEdit<std::string>>();
        return *targets;
    }
};

struct PrimSpec {
    enum class Kind : uint8_t { Over, Def, Class } kind = Kind::Over;
    std::string type;
    std::optional<bool> active, instanceable;
    bool clips = false, relocates = false;
    /// De dónde más sale este objeto.
    struct Arcs {
        ListEdit<Reference> references, payloads;
        ListEdit<std::string> inherits, specializes, variantSets;
        std::map<std::string, std::string> selection;
        std::map<std::string, std::map<std::string, std::unique_ptr<PrimSpec>>> variants;
    };
    std::unique_ptr<Arcs> arcs;
    std::map<std::string, Property, std::less<>> properties;
    std::map<std::string, std::unique_ptr<PrimSpec>, std::less<>> children;
    std::vector<std::string> order, reorder;  ///< Nombres de los hijos.

    Arcs& editArcs() {
        if (!arcs) arcs = std::make_unique<Arcs>();
        return *arcs;
    }
    PrimSpec& child(const std::string& name);
};

struct Layer {
    virtual ~Layer() = default;
    /// Lee del archivo un valor guardado. Se puede llamar desde varios hilos.
    ValuePtr load(const Stored& s) const { return s.ready ? s.ready : s.place ? fetch(s.place) : nullptr; }

    PrimSpec root;
    std::filesystem::path file;  ///< En el disco.
    std::string inner;           ///< Dentro del usdz, si está en uno.
    std::string defaultPrim, upAxis;
    std::optional<double> metersPerUnit, firstCode, lastCode, codesPerSecond, framesPerSecond;
    struct Sub {
        std::string file;
        Timing timing;
    };
    std::vector<Sub> subLayers;

    double codes() const { return codesPerSecond ? *codesPerSecond : framesPerSecond ? *framesPerSecond : 24; }

private:
    virtual ValuePtr fetch(uint64_t) const { return nullptr; }
};

/// Lee .usda. `bytes` ya no hace falta después.
std::shared_ptr<Layer> readText(std::string_view bytes);
/// Lee .usdc. Los valores grandes se quedan en `bytes`, que mantiene vivo `owner`.
std::shared_ptr<Layer> readCrate(std::string_view bytes, std::shared_ptr<const void> owner);

/// Ruta completa de un objeto o propiedad, sin variantes. `from` es el objeto que la nombra.
std::string fullPath(std::string_view path, std::string_view from);
/// Cierto si `path` es `base` o cuelga de él.
bool within(std::string_view path, std::string_view base);

template <class T>
void ListEdit<T>::apply(std::vector<T>& to) const {
    if (whole) {
        to = items;
        return;
    }
    const auto drop = [&](const std::vector<T>& gone) {
        if (gone.empty()) return;
        const std::set<T> all(gone.begin(), gone.end());
        std::erase_if(to, [&](const T& t) { return all.contains(t); });
    };
    drop(deleted);
    if (!added.empty()) {
        std::set<T> have(to.begin(), to.end());
        for (const T& t : added)
            if (have.insert(t).second) to.push_back(t);
    }
    drop(prepended);
    to.insert(to.begin(), prepended.begin(), prepended.end());
    drop(appended);
    to.insert(to.end(), appended.begin(), appended.end());
    if (ordered.empty()) return;
    // Los nombrados van en el orden pedido, y cada uno se lleva a los que le siguen.
    std::map<T, std::vector<T>> groups;
    for (const T& t : ordered) groups[t];
    std::vector<T> out, *into = &out;
    for (const T& t : to) {
        if (const auto it = groups.find(t); it != groups.end()) into = &it->second;
        into->push_back(t);
    }
    for (const T& t : ordered) {
        auto& group = groups[t];
        out.insert(out.end(), group.begin(), group.end());
        group.clear();
    }
    to = std::move(out);
}

}  // namespace ff::formats::usd
