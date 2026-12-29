#pragma once

#include "formats/usd_layer.h"

#include <set>
#include <span>

/// La escena USD que resulta de combinar todos los archivos.
namespace ff::formats::usd {

/// Dónde está un archivo: en el disco o dentro de un usdz.
struct Place {
    std::filesystem::path file;
    std::string inner;
    bool operator<(const Place& o) const { return std::tie(file, inner) < std::tie(o.file, o.inner); }
};

/// Abre los archivos que se nombran unos a otros, una sola vez cada uno.
class Files {
public:
    Files(const ImportOptions& options, const std::filesystem::path& first, std::string_view bytes);
    /// El archivo que se está importando. En un usdz, el primero que lleva dentro.
    std::shared_ptr<Layer> first() const { return first_; }
    /// Lanza std::runtime_error si no se puede leer.
    std::shared_ptr<Layer> open(const Place& place);
    /// Lugar de `name` cuando lo nombra `from`.
    static Place locate(const std::string& name, const Layer& from);
    /// Contenido de un archivo que va dentro de un usdz.
    std::string_view inside(const Place& place);

private:
    struct Package {
        std::shared_ptr<const std::string> bytes;
        std::map<std::string, std::string_view> files;
        std::string first;  ///< La escena que se abre si no se nombra ninguna.
    };
    const Package& package(const std::filesystem::path& file);
    static Package unzip(std::shared_ptr<const std::string> bytes);
    std::shared_ptr<Layer> parse(const Place& place, std::string_view bytes, std::shared_ptr<const std::string> owner);

    const ImportOptions& options_;
    std::map<std::filesystem::path, Package> packages_;
    std::map<Place, std::shared_ptr<Layer>> layers_;
    std::shared_ptr<Layer> first_;
};

/// Archivos que se suman con `subLayers`, el que más manda primero.
struct Stack {
    struct Entry {
        std::shared_ptr<const Layer> layer;
        Timing timing;
    };
    std::vector<Entry> layers;
    double codes() const { return layers[0].layer->codes(); }
};

/// De qué sitios sale un objeto, en árbol: cada nodo cuelga del que lo pide.
struct Index {
    enum class Arc : uint8_t { Root, Inherit, Variant, Reference, Payload, Specialize };
    struct Node {
        Arc arc = Arc::Root;
        size_t parent = 0;
        size_t depth = 0;  ///< A qué altura del árbol de objetos se pidió.
        const Stack* stack = nullptr;
        std::string path;            ///< En sus propios archivos.
        std::string source, target;  ///< Qué ruta suya equivale a cuál del padre.
        Timing timing;               ///< Respecto al padre.
        std::vector<const PrimSpec*> specs;  ///< Uno por archivo de `stack`, o nulo.
        std::set<std::string> sets;          ///< Grupos de variantes ya resueltos.
        bool expanded = false;
        bool implied = false;   ///< Su clase ya se buscó también en quien trae este archivo.
        bool hidden = false;  ///< Es una copia: lo que diga de sus hijos no cuenta.
    };
    std::vector<Node> nodes;

    /// Nodos del que más manda al que menos.
    std::vector<size_t> order() const;
    /// La ruta de un nodo, vista desde la escena. Vacía si queda fuera de lo que se ha traído.
    std::string toStage(size_t node, std::string path) const;
};

/// Valor de un atributo ya resuelto, que quizá cambia con el tiempo.
struct Attr {
    const Property* from = nullptr;
    std::shared_ptr<const Layer> layer;
    Timing timing;
    std::string type, interpolation, colorSpace;
    int elementSize = 1;
    bool spline = false;  ///< Tiene una curva que no se sabe leer.

    explicit operator bool() const { return from != nullptr; }
    bool animated() const { return from && from->samples && from->samples->size() > 1; }
    bool sampled() const { return from && from->samples && !from->samples->empty(); }
    /// En el tiempo de la escena. Nulo si no hay valor.
    ValuePtr at(double time) const;
    double stageTime(double inside) const { return timing.offset + timing.scale * inside; }
};

struct Prim {
    struct Opinion {
        const PrimSpec* spec;
        std::shared_ptr<const Layer> layer;
        Timing timing;
        size_t node;
        bool hidden;
    };
    std::string path, type;
    std::shared_ptr<const Prim> parent;
    std::shared_ptr<const Index> index;
    std::vector<Opinion> opinions;  ///< La que más manda, primero.
    bool active = true, defined = false, abstract = false, instance = false;

    std::string name() const { return path.substr(path.rfind('/') + 1); }
    Attr attr(std::string_view name) const;
    bool has(std::string_view name) const;
    /// Rutas de una relación o de una conexión, en la escena.
    std::vector<std::string> targets(std::string_view name) const;
    std::vector<std::string> childNames() const;
    std::vector<std::string> propertyNames() const;
    ValuePtr value(std::string_view name, double time) const { return attr(name).at(time); }
    std::string token(std::string_view name, double time) const {
        const auto v = value(name, time);
        return v ? v->text() : std::string();
    }
};
using PrimPtr = std::shared_ptr<const Prim>;

class Stage {
public:
    Stage(Files& files, const ImportOptions& options);
    const Layer& root() const { return *files_.first(); }
    /// Nulo si no existe.
    PrimPtr find(const std::string& path);
    PrimPtr child(const PrimPtr& parent, const std::string& name);
    /// Avisa una sola vez de cada cosa.
    void warn(const std::string& text);
    Files& files() { return files_; }
    const ImportOptions& options() const { return options_; }

private:
    using IndexPtr = std::shared_ptr<const Index>;
    const Stack* stackOf(const std::shared_ptr<Layer>& layer);
    void addLayers(Stack& stack, const std::shared_ptr<Layer>& layer, const Timing& timing, std::vector<const Layer*>& chain);
    IndexPtr raw(const Stack* stack, const std::string& path);
    IndexPtr full(const Stack* stack, const std::string& path);
    Index below(const Index& parent, const std::string& name);
    void expand(Index& index);
    void expandArcs(Index& index, size_t node);
    void imply(Index& index);
    void expandVariants(Index& index);
    static bool loops(const Index& index, size_t node, const Stack* stack, const std::string& path);
    bool graft(Index& index, size_t node, Index::Arc arc, const Stack* stack, const std::string& path, const Timing& timing);
    PrimPtr makePrim(IndexPtr index, const std::string& path, PrimPtr parent);

    Files& files_;
    const ImportOptions& options_;
    std::set<std::string> warned_;
    std::map<const Layer*, std::unique_ptr<Stack>> stacks_;
    std::map<std::pair<const Stack*, std::string>, IndexPtr> raw_, full_;
    std::set<std::pair<const Stack*, std::string>> building_;
    std::map<std::string, PrimPtr> prims_;
    size_t depth_ = 0, work_ = 0;
};

}  // namespace ff::formats::usd
