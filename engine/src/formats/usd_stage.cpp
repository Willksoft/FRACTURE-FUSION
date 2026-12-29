#include "formats/usd_stage.h"

#include "ff/files.h"

#include <Eigen/Geometry>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace ff::formats::usd {
namespace {

constexpr size_t kMostNodes = 5000;      ///< Sitios de los que sale un solo objeto.
constexpr size_t kMostChained = 200;     ///< Archivos que llaman a otros, uno tras otro.
constexpr size_t kMostWork = 100'000'000;

size_t levels(std::string_view path) { return path == "/" ? 0 : size_t(std::count(path.begin(), path.end(), '/')); }
std::string join(const std::string& path, std::string_view name) { return (path == "/" ? "" : path) + "/" + std::string(name); }
std::string upper(const std::string& path) {
    const size_t cut = path.rfind('/');
    return cut == 0 || cut == std::string::npos ? "/" : path.substr(0, cut);
}

std::string ending(std::string_view name) {
    std::string out(name.substr(std::min(name.rfind('.'), name.size())));
    for (char& c : out) c = char(std::tolower(uint8_t(c)));
    return out;
}

ValuePtr between(const ValuePtr& a, const ValuePtr& b, double u) {
    const auto mix = [&](const auto& x, const auto& y) -> ValuePtr {
        auto out = std::make_shared<Value>(*a);
        using List = std::decay_t<decltype(x)>;
        auto& to = std::get<List>(out->data);
        using T = typename List::value_type;
        if (a->quat) {
            for (size_t i = 0; i + 4 <= to.size(); i += 4) {
                using Q = Eigen::Quaterniond;
                const Q q = Q(x[i], x[i + 1], x[i + 2], x[i + 3]).slerp(u, Q(y[i], y[i + 1], y[i + 2], y[i + 3]));
                to[i] = T(q.w()), to[i + 1] = T(q.x()), to[i + 2] = T(q.y()), to[i + 3] = T(q.z());
            }
        } else
            for (size_t i = 0; i < to.size(); ++i) to[i] = T((1 - u) * double(x[i]) + u * double(y[i]));
        return out;
    };
    if (a->size() != b->size() || a->width != b->width) return a;
    if (const auto *x = std::get_if<std::vector<float>>(&a->data), *y = std::get_if<std::vector<float>>(&b->data); x && y) return mix(*x, *y);
    if (const auto *x = std::get_if<std::vector<double>>(&a->data), *y = std::get_if<std::vector<double>>(&b->data); x && y) return mix(*x, *y);
    return a;
}

bool exists(const Index::Node& n) {
    return std::any_of(n.specs.begin(), n.specs.end(), [](const PrimSpec* s) { return s != nullptr; });
}

/// Los enteros se guardan como números normales, pero no tienen pasos intermedios.
bool isStepped(std::string_view type) { return type.starts_with("int") || type.starts_with("uint") || type.starts_with("bool") || type.starts_with("uchar") || type.starts_with("timecode"); }

}  // namespace

// --- Archivos

Files::Files(const ImportOptions& options, const std::filesystem::path& first, std::string_view bytes) : options_(options) {
    auto copy = std::make_shared<const std::string>(bytes);
    const std::filesystem::path file = first.lexically_normal();
    if (bytes.starts_with("PK\x03\x04")) {
        const Package& p = packages_[file] = unzip(copy);
        const Place place{file, p.first};
        first_ = layers_[place] = parse(place, p.files.at(p.first), copy);
    } else first_ = layers_[{file, {}}] = parse({file, {}}, *copy, copy);
}

Files::Package Files::unzip(std::shared_ptr<const std::string> bytes) {
    Package out;
    out.bytes = bytes;
    const std::string_view all = *bytes;
    constexpr const char* bad = "El archivo USDZ está dañado";
    // El índice va al final, detrás de los archivos y antes de un posible comentario.
    const size_t last = all.rfind("PK\x05\x06");
    if (last == std::string_view::npos || all.size() - last < 22) throw CookError(bad);
    ByteReader tail(all.substr(last + 10));
    const size_t count = tail.read<uint16_t>();
    tail.take(4);
    const size_t start = tail.read<uint32_t>();
    if (start > all.size()) throw CookError(bad);
    ByteReader in(all.substr(start));
    for (size_t i = 0; i < count; ++i) {
        if (in.take(4) != "PK\x01\x02") throw CookError(bad);
        in.take(6);
        const auto method = in.read<uint16_t>();
        in.take(8);
        const size_t packed = in.read<uint32_t>(), size = in.read<uint32_t>();
        const size_t nameSize = in.read<uint16_t>(), extra = in.read<uint16_t>(), comment = in.read<uint16_t>();
        in.take(8);
        const size_t local = in.read<uint32_t>();
        const std::string name(in.take(nameSize));
        in.take(extra + comment);
        if (name.ends_with('/')) continue;
        if (method != 0 || packed != size) throw CookError("El archivo USDZ está comprimido, y los de verdad no lo están. Expórtalo otra vez");
        if (local > all.size()) throw CookError(bad);
        ByteReader head(all.substr(local));
        if (head.take(4) != "PK\x03\x04") throw CookError(bad);
        head.take(22);
        const size_t skipName = head.read<uint16_t>(), skipExtra = head.read<uint16_t>();
        head.take(skipName + skipExtra);
        out.files[name] = head.take(size);
        const std::string kind = ending(name);
        if (out.first.empty() && (kind == ".usdc" || kind == ".usda" || kind == ".usd")) out.first = name;
    }
    if (out.first.empty()) throw CookError("El archivo USDZ no lleva ninguna escena dentro");
    return out;
}

const Files::Package& Files::package(const std::filesystem::path& file) {
    if (const auto it = packages_.find(file); it != packages_.end()) return it->second;
    needs(options_, file);
    return packages_[file] = unzip(std::make_shared<const std::string>(readFile(file)));
}

std::string_view Files::inside(const Place& place) {
    const Package& p = package(place.file);
    const auto it = p.files.find(place.inner);
    if (it == p.files.end()) throw CookError("En «" + toUtf8(place.file.filename()) + "» no está «" + place.inner + "»");
    return it->second;
}

std::shared_ptr<Layer> Files::parse(const Place& place, std::string_view bytes, std::shared_ptr<const std::string> owner) {
    auto layer = bytes.starts_with("PXR-USDC") ? readCrate(bytes, std::move(owner)) : bytes.starts_with("#usda ") ? readText(bytes) : nullptr;
    if (!layer) throw CookError("«" + (place.inner.empty() ? toUtf8(place.file.filename()) : place.inner) + "» no es un archivo USD");
    layer->file = place.file;
    layer->inner = place.inner;
    return layer;
}

std::shared_ptr<Layer> Files::open(const Place& place) {
    if (const auto it = layers_.find(place); it != layers_.end()) {
        if (!it->second) throw CookError("No se puede usar «" + toUtf8(place.file) + "»");
        return it->second;
    }
    auto& layer = layers_[place];
    if (!place.inner.empty()) {
        const auto bytes = inside(place);
        return layer = parse(place, bytes, package(place.file).bytes);
    }
    if (ending(toUtf8(place.file)) == ".usdz") return layer = open({place.file, package(place.file).first});
    needs(options_, place.file);
    const auto bytes = std::make_shared<const std::string>(readFile(place.file));
    return layer = parse(place, *bytes, bytes);
}

Place Files::locate(const std::string& name, const Layer& from) {
    // «cosas.usdz[dentro/silla.usda]»
    if (const size_t open = name.find('['); open != std::string::npos && name.ends_with(']')) {
        Place out = locate(name.substr(0, open), from);
        out.inner = name.substr(open + 1, name.size() - open - 2);
        return out;
    }
    std::string clean = name;
    std::replace(clean.begin(), clean.end(), '\\', '/');
    const std::filesystem::path file = fromUtf8(clean);
    if (!from.inner.empty() && !file.is_absolute()) {
        std::string inner = toUtf8((fromUtf8(from.inner).parent_path() / file).lexically_normal());
        return {from.file, std::move(inner)};
    }
    return {(from.file.parent_path() / file).lexically_normal(), {}};
}

// --- Árbol de cada objeto

std::vector<size_t> Index::order() const {
    std::vector<std::vector<size_t>> children(nodes.size());
    for (size_t i = 1; i < nodes.size(); ++i) children[nodes[i].parent].push_back(i);
    for (auto& list : children)
        std::stable_sort(list.begin(), list.end(), [&](size_t a, size_t b) {
            const Node &x = nodes[a], &y = nodes[b];
            return x.arc != y.arc ? x.arc < y.arc : x.depth > y.depth;
        });
    // Lo que se especializa manda menos que todo lo demás.
    std::vector<size_t> out, starts{0};
    for (size_t s = 0; s < starts.size(); ++s) {
        std::vector<size_t> pending{starts[s]};
        while (!pending.empty()) {
            const size_t n = pending.back();
            pending.pop_back();
            out.push_back(n);
            for (auto it = children[n].rbegin(); it != children[n].rend(); ++it)
                if (nodes[*it].arc != Arc::Specialize) pending.push_back(*it);
            for (size_t c : children[n])
                if (nodes[c].arc == Arc::Specialize) starts.push_back(c);
        }
    }
    return out;
}

std::string Index::toStage(size_t node, std::string path) const {
    for (; node != 0; node = nodes[node].parent) {
        const Node& n = nodes[node];
        if (within(path, n.source)) path = n.target + path.substr(n.source.size());
        else if (n.arc == Arc::Reference || n.arc == Arc::Payload) return {};
    }
    return path;
}

Stage::Stage(Files& files, const ImportOptions& options) : files_(files), options_(options) {}

void Stage::warn(const std::string& text) {
    if (warned_.insert(text).second && warned_.size() <= 50) formats::warn(options_, text);
}

const Stack* Stage::stackOf(const std::shared_ptr<Layer>& layer) {
    auto& stack = stacks_[layer.get()];
    if (!stack) {
        stack = std::make_unique<Stack>();
        std::vector<const Layer*> chain;
        addLayers(*stack, layer, {}, chain);
    }
    return stack.get();
}

void Stage::addLayers(Stack& stack, const std::shared_ptr<Layer>& layer, const Timing& timing, std::vector<const Layer*>& chain) {
    if (std::find(chain.begin(), chain.end(), layer.get()) != chain.end()) {
        warn("Un archivo USD se incluye a sí mismo: «" + toUtf8(layer->file.filename()) + "»");
        return;
    }
    if (chain.size() > kMostChained || stack.layers.size() > kMostNodes) throw CookError("Los archivos USD se llaman unos a otros demasiadas veces");
    stack.layers.push_back({layer, timing});
    if (layer->root.relocates) warn("El archivo cambia objetos de sitio con «relocates», y eso no se puede leer");
    chain.push_back(layer.get());
    for (const Layer::Sub& sub : layer->subLayers) {
        if (sub.file.empty()) continue;
        try {
            const auto next = files_.open(Files::locate(sub.file, *layer));
            Timing t = sub.timing;
            t.scale *= layer->codes() / next->codes();
            addLayers(stack, next, timing * t, chain);
        } catch (const std::runtime_error& e) {
            warn(e.what());
        }
    }
    chain.pop_back();
}

Stage::IndexPtr Stage::raw(const Stack* stack, const std::string& path) {
    const std::pair key(stack, path);
    if (const auto it = raw_.find(key); it != raw_.end()) return it->second;
    Index out;
    if (path == "/") {
        Index::Node& n = out.nodes.emplace_back();
        n.stack = stack;
        n.path = n.source = n.target = "/";
        for (const auto& l : stack->layers) n.specs.push_back(&l.layer->root);
        n.expanded = true;
    } else {
        if (++depth_ > kMostChained) throw CookError("Los archivos USD se llaman unos a otros demasiadas veces");
        building_.insert(key);
        out = below(*full(stack, upper(path)), path.substr(path.rfind('/') + 1));
        building_.erase(key);
        --depth_;
    }
    return raw_[key] = std::make_shared<const Index>(std::move(out));
}

Stage::IndexPtr Stage::full(const Stack* stack, const std::string& path) {
    const std::pair key(stack, path);
    if (const auto it = full_.find(key); it != full_.end()) return it->second;
    Index out = *raw(stack, path);
    expandVariants(out);
    return full_[key] = std::make_shared<const Index>(std::move(out));
}

Index Stage::below(const Index& parent, const std::string& name) {
    const size_t count = parent.nodes.size();
    std::vector<Index::Node> nodes(count);
    std::vector<bool> keep(count, false);
    for (size_t i = count; i-- > 0;) {
        const Index::Node& from = parent.nodes[i];
        Index::Node& n = nodes[i];
        n.arc = from.arc;
        n.parent = from.parent;
        n.depth = from.depth;
        n.stack = from.stack;
        n.path = join(from.path, name);
        n.source = from.source;
        n.target = from.target;
        n.timing = from.timing;
        n.implied = from.implied;
        n.specs.assign(from.specs.size(), nullptr);
        for (size_t s = 0; s < from.specs.size(); ++s) {
            if (from.hidden || !from.specs[s]) continue;
            const auto it = from.specs[s]->children.find(name);
            if (it == from.specs[s]->children.end()) continue;
            n.specs[s] = it->second.get();
            keep[i] = true;
        }
        // Un nodo cuelga siempre de uno anterior.
        if (i == 0) keep[0] = true;
        else if (keep[i]) keep[n.parent] = true;
    }
    Index out;
    std::vector<size_t> moved(count, 0);
    for (size_t i = 0; i < count; ++i) {
        if (!keep[i]) continue;
        moved[i] = out.nodes.size();
        nodes[i].parent = moved[nodes[i].parent];
        out.nodes.push_back(std::move(nodes[i]));
    }
    expand(out);
    return out;
}

void Stage::expand(Index& index) {
    if ((work_ += index.nodes.size()) > kMostWork) throw CookError("El archivo USD tiene demasiados objetos");
    for (size_t i = 0; i < index.nodes.size(); ++i)
        if (!std::exchange(index.nodes[i].expanded, true)) expandArcs(index, i);
    imply(index);
}

void Stage::expandArcs(Index& index, size_t node) {
    const Stack* stack = index.nodes[node].stack;
    const std::vector<const PrimSpec*> specs = index.nodes[node].specs;
    std::vector<std::string> inherits, specializes;
    std::vector<Reference> references, payloads;
    // Los nombres de archivo dependen de quién los dice: se completan antes de juntar las listas.
    std::map<std::string, Place> places;
    const auto located = [&](const ListEdit<Reference>& edit, const Stack::Entry& from) {
        ListEdit<Reference> out = edit;
        for (auto* list : {&out.items, &out.added, &out.prepended, &out.appended, &out.deleted, &out.ordered})
            for (Reference& r : *list) {
                // Dentro de los mismos archivos el tiempo ya lo ajusta cada capa.
                if (r.file.empty()) continue;
                r.timing = from.timing * r.timing;
                r.timing.scale *= from.layer->codes();
                const Place place = Files::locate(r.file, *from.layer);
                r.file = toUtf8(place.file) + "[" + place.inner + "]";
                places[r.file] = place;
            }
        return out;
    };
    bool any = false;
    for (size_t s = specs.size(); s-- > 0;) {
        if (!specs[s]) continue;
        if (specs[s]->clips) warn("El archivo reparte su animación en varios archivos con «clips», y eso no se puede leer");
        if (!specs[s]->arcs) continue;
        any = true;
        const auto& a = *specs[s]->arcs;
        a.inherits.apply(inherits);
        a.specializes.apply(specializes);
        located(a.references, stack->layers[s]).apply(references);
        located(a.payloads, stack->layers[s]).apply(payloads);
    }
    if (!any) return;
    for (const auto* list : {&references, &payloads})
        for (const Reference& r : *list) {
            const auto arc = list == &references ? Index::Arc::Reference : Index::Arc::Payload;
            const Stack* target = stack;
            Timing timing = r.timing;
            std::string path = r.prim;
            const Place place = r.file.empty() ? Place{} : places[r.file];
            if (!r.file.empty()) {
                try {
                    target = stackOf(files_.open(place));
                } catch (const std::runtime_error& e) {
                    warn(e.what());
                    continue;
                }
                timing.scale /= target->codes();
            }
            if (path.empty()) {
                path = target->layers[0].layer->defaultPrim;
                if (path.empty()) {
                    warn("«" + toUtf8(place.file.filename()) + "» no dice cuál es su objeto principal, y no se puede traer");
                    continue;
                }
                path = fullPath(path, "/");
            }
            if (!graft(index, node, arc, target, path, timing)) warn("No se encuentra el objeto «" + path + "»" + (r.file.empty() ? "" : " en «" + toUtf8(place.file.filename()) + "»"));
        }
    // Las clases al final: si algo de arriba ya trae ese mismo sitio, no se repite.
    for (const auto& path : inherits) graft(index, node, Index::Arc::Inherit, stack, path, {});
    for (const auto& path : specializes) graft(index, node, Index::Arc::Specialize, stack, path, {});
}

/// Un sitio no puede salir de sí mismo, ni de lo que cuelga de él.
bool Stage::loops(const Index& index, size_t node, const Stack* stack, const std::string& path) {
    for (;; node = index.nodes[node].parent) {
        const auto& up = index.nodes[node];
        if (up.stack == stack && (within(up.path, path) || within(path, up.path))) return true;
        if (node == 0) return false;
    }
}

bool Stage::graft(Index& index, size_t node, Index::Arc arc, const Stack* stack, const std::string& path, const Timing& timing) {
    if (path == "/" || path.find('.') != std::string::npos) return false;
    if (building_.contains({stack, path}) || loops(index, node, stack, path)) {
        warn("El objeto «" + path + "» se incluye a sí mismo");
        return true;
    }
    const IndexPtr sub = raw(stack, path);
    // Una clase puede faltar aquí y estar en quien trae este archivo.
    if ((arc == Index::Arc::Reference || arc == Index::Arc::Payload) && std::none_of(sub->nodes.begin(), sub->nodes.end(), exists)) return false;
    const size_t base = index.nodes.size();
    // Lo que trae una clase y ya estaba no se repite.
    const bool isClass = arc == Index::Arc::Inherit || arc == Index::Arc::Specialize;
    const auto repeated = [&](const Index::Node& n) {
        return isClass && n.arc != Index::Arc::Variant && std::any_of(index.nodes.begin(), index.nodes.begin() + std::ptrdiff_t(base), [&](const Index::Node& o) { return o.stack == n.stack && o.path == n.path && exists(o); });
    };
    if (repeated(sub->nodes[0])) return true;
    if (base + sub->nodes.size() > kMostNodes) throw CookError("Un objeto del archivo USD sale de demasiados sitios");
    std::vector<size_t> moved(sub->nodes.size(), 0);
    for (size_t i = 0; i < sub->nodes.size(); ++i) {
        const auto& from = sub->nodes[i];
        if (i > 0 && (moved[from.parent] == 0 || repeated(from) || loops(index, node, from.stack, from.path))) continue;
        moved[i] = index.nodes.size();
        index.nodes.push_back(from);
        index.nodes.back().parent = moved[from.parent];
        index.nodes.back().implied = false;
    }
    Index::Node& top = index.nodes[base];
    top.arc = arc;
    top.parent = node;
    top.source = path;
    top.target = index.nodes[node].path;
    top.depth = levels(top.target);
    top.timing = timing;
    return true;
}

/// Quien trae un objeto que hereda de una clase puede cambiar esa clase desde fuera.
void Stage::imply(Index& index) {
    for (size_t i = 1; i < index.nodes.size(); ++i) {
        const auto arc = index.nodes[i].arc;
        if ((arc != Index::Arc::Inherit && arc != Index::Arc::Specialize) || std::exchange(index.nodes[i].implied, true)) continue;
        std::string path = index.nodes[i].path;
        for (size_t p = index.nodes[i].parent; p != 0; p = index.nodes[p].parent) {
            const auto& from = index.nodes[p];
            if (within(path, from.source)) path = from.target + path.substr(from.source.size());
            else if (within(path, from.target)) break;  // ese nombre es aquí de otra cosa
            if (from.arc != Index::Arc::Reference && from.arc != Index::Arc::Payload) continue;
            const size_t to = from.parent;
            const bool known = std::any_of(index.nodes.begin() + 1, index.nodes.end(), [&](const auto& n) { return n.parent == to && n.arc == arc && n.path == path; });
            const Stack* stack = index.nodes[to].stack;
            // En los mismos archivos, la misma clase ya está puesta.
            const bool same = stack == index.nodes[i].stack && path == index.nodes[i].path;
            if (known || same) continue;
            if (building_.contains({stack, path}) || loops(index, to, stack, path) || !graft(index, to, arc, stack, path, {})) break;
        }
    }
}

void Stage::expandVariants(Index& index) {
    while (true) {
        const auto order = index.order();
        bool changed = false;
        for (size_t n : order) {
            std::vector<std::string> names;
            const auto specs = index.nodes[n].specs;
            for (size_t s = specs.size(); s-- > 0;)
                if (specs[s] && specs[s]->arcs) specs[s]->arcs->variantSets.apply(names);
            for (const std::string& set : names) {
                if (!index.nodes[n].sets.insert(set).second) continue;
                const std::string* chosen = nullptr;
                for (size_t k = 0; k < order.size() && !chosen; ++k)
                    for (const PrimSpec* s : index.nodes[order[k]].specs) {
                        if (!s || !s->arcs) continue;
                        if (const auto it = s->arcs->selection.find(set); it != s->arcs->selection.end()) {
                            chosen = &it->second;
                            break;
                        }
                    }
                if (!chosen || chosen->empty()) continue;
                Index::Node v;
                v.arc = Index::Arc::Variant;
                v.parent = n;
                v.stack = index.nodes[n].stack;
                v.path = v.source = v.target = index.nodes[n].path;
                v.depth = levels(v.path);
                bool any = false;
                for (const PrimSpec* s : specs) {
                    const PrimSpec* found = nullptr;
                    if (s && s->arcs)
                        if (const auto it = s->arcs->variants.find(set); it != s->arcs->variants.end())
                            if (const auto one = it->second.find(*chosen); one != it->second.end()) found = one->second.get();
                    v.specs.push_back(found);
                    any |= found != nullptr;
                }
                if (!any) continue;
                if (index.nodes.size() >= kMostNodes) throw CookError("Un objeto del archivo USD sale de demasiados sitios");
                index.nodes.push_back(std::move(v));
                changed = true;
            }
            if (changed) break;
        }
        if (!changed) break;
        expand(index);
    }
    // De un objeto que es copia de otro solo cuentan los hijos que trae la copia.
    bool instance = false, decided = false;
    for (size_t n : index.order())
        for (const PrimSpec* s : index.nodes[n].specs)
            if (s && s->instanceable && !std::exchange(decided, true)) instance = *s->instanceable;
    if (!instance) return;
    std::vector<bool> own(index.nodes.size(), false), says(index.nodes.size(), false);
    for (size_t i = index.nodes.size(); i-- > 1;) {
        says[i] = says[i] || exists(index.nodes[i]);
        if (says[i]) says[index.nodes[i].parent] = true;
    }
    bool any = false;
    for (size_t i = 1; i < index.nodes.size(); ++i) {
        const auto& n = index.nodes[i];
        own[i] = own[n.parent] || (n.path == n.source && says[i]);
        any = any || own[i];
    }
    for (size_t i = 0; any && i < index.nodes.size(); ++i) index.nodes[i].hidden = !own[i];
}

PrimPtr Stage::makePrim(IndexPtr index, const std::string& path, PrimPtr parent) {
    auto out = std::make_shared<Prim>();
    std::vector<Timing> timing(index->nodes.size());
    for (size_t i = 1; i < timing.size(); ++i) {
        const auto& n = index->nodes[i];
        timing[i] = timing[n.parent] * n.timing;
    }
    std::optional<bool> active, instance;
    int certain = 0;  // 1: solo hereda de una clase; 2: se define de verdad
    for (size_t n : index->order()) {
        const auto& node = index->nodes[n];
        const bool borrowed = (node.arc == Index::Arc::Inherit || node.arc == Index::Arc::Specialize) && node.path == node.source;
        for (size_t s = 0; s < node.specs.size(); ++s) {
            const PrimSpec* spec = node.specs[s];
            if (!spec) continue;
            const auto& from = node.stack->layers[s];
            out->opinions.push_back({spec, from.layer, timing[n] * from.timing, n, node.hidden});
            if (out->type.empty()) out->type = spec->type;
            if (!active) active = spec->active;
            if (!instance) instance = spec->instanceable;
            const bool isClass = spec->kind == PrimSpec::Kind::Class;
            const int says = spec->kind == PrimSpec::Kind::Over ? 0 : isClass && borrowed ? 1 : 2;
            if (says > certain) {
                certain = says;
                out->abstract = isClass;
            }
        }
    }
    if (out->opinions.empty()) return nullptr;
    out->path = path;
    out->defined = certain > 0 || path == "/";
    out->active = active.value_or(true);
    out->instance = instance.value_or(false);
    out->index = std::move(index);
    out->parent = std::move(parent);
    return out;
}

PrimPtr Stage::child(const PrimPtr& parent, const std::string& name) {
    auto index = std::make_shared<Index>(below(*parent->index, name));
    expandVariants(*index);
    return makePrim(std::move(index), join(parent->path, name), parent);
}

PrimPtr Stage::find(const std::string& path) {
    if (const auto it = prims_.find(path); it != prims_.end()) return it->second;
    if (path.empty() || path[0] != '/' || levels(path) > size_t(kMostDepth) || path.find('.') != std::string::npos) return nullptr;
    PrimPtr out;
    if (path == "/") out = makePrim(full(stackOf(files_.first()), path), path, nullptr);
    else if (const PrimPtr up = find(upper(path))) out = child(up, path.substr(path.rfind('/') + 1));
    return prims_[path] = out;
}

// --- Valores

Attr Prim::attr(std::string_view name) const {
    Attr out;
    for (const Opinion& o : opinions) {
        const auto it = o.spec->properties.find(name);
        if (it == o.spec->properties.end() || it->second.link) continue;
        const Property& p = it->second;
        if (out.type.empty()) out.type = p.type;
        if (out.interpolation.empty()) out.interpolation = p.interpolation;
        if (out.colorSpace.empty()) out.colorSpace = p.colorSpace;
        if (out.elementSize == 1 && p.elementSize > 0) out.elementSize = p.elementSize;
        if (out.from || out.spline) continue;
        out.spline = p.spline;
        if (!(p.samples && !p.samples->empty()) && !p.value.any()) continue;
        out.from = &p;
        out.layer = o.layer;
        out.timing = o.timing;
    }
    return out;
}

bool Prim::has(std::string_view name) const {
    return std::any_of(opinions.begin(), opinions.end(), [&](const Opinion& o) { return o.spec->properties.find(name) != o.spec->properties.end(); });
}

std::vector<std::string> Prim::targets(std::string_view name) const {
    std::vector<std::string> out;
    for (size_t i = opinions.size(); i-- > 0;) {
        const Opinion& o = opinions[i];
        const auto it = o.spec->properties.find(name);
        if (it == o.spec->properties.end() || !it->second.targets) continue;
        ListEdit<std::string> edit = *it->second.targets;
        for (auto* list : {&edit.items, &edit.added, &edit.prepended, &edit.appended, &edit.deleted, &edit.ordered}) {
            for (std::string& p : *list) p = index->toStage(o.node, std::move(p));
            std::erase(*list, std::string());
        }
        edit.apply(out);
    }
    return out;
}

std::vector<std::string> Prim::childNames() const {
    std::vector<std::string> out;
    std::set<std::string> known;
    for (size_t i = opinions.size(); i-- > 0;) {
        if (opinions[i].hidden) continue;
        for (const std::string& name : opinions[i].spec->order)
            if (known.insert(name).second) out.push_back(name);
        ListEdit<std::string> order;
        order.ordered = opinions[i].spec->reorder;
        order.apply(out);
    }
    return out;
}

std::vector<std::string> Prim::propertyNames() const {
    std::set<std::string> out;
    for (const Opinion& o : opinions)
        for (const auto& [name, p] : o.spec->properties) out.insert(name);
    return {out.begin(), out.end()};
}

ValuePtr Attr::at(double time) const {
    const auto some = [](ValuePtr v) { return v && v->blocked() ? nullptr : v; };
    if (!from) return nullptr;
    if (!sampled()) return some(layer->load(from->value));
    const auto& list = *from->samples;
    const double t = timing.inside(time);
    const auto after = size_t(std::upper_bound(list.begin(), list.end(), t, [](double v, const Sample& s) { return v < s.time; }) - list.begin());
    if (after == 0) return some(layer->load(list.front().value));
    const Sample& a = list[after - 1];
    ValuePtr first = some(layer->load(a.value));
    if (!first || after == list.size() || !(t > a.time) || isStepped(type)) return first;
    const ValuePtr second = some(layer->load(list[after].value));
    return second ? between(first, second, (t - a.time) / (list[after].time - a.time)) : first;
}

}  // namespace ff::formats::usd
