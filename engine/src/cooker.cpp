#include "ff/cooker.h"

#include "ff/animation.h"
#include "hash.h"

#include <algorithm>
#include <chrono>
#include <new>
#include <set>

namespace ff {
namespace {

void addValue(Hasher& h, const ParamValue& value) {
    std::visit(
        [&](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::string>)
                h.add(std::string_view(v));
            else if constexpr (std::is_same_v<T, Vec3>)
                for (int i = 0; i < 3; ++i) h.add(double(v[i]));
            else
                h.add(double(v));
        },
        value);
}

/// Identifica la receta de un nodo y de todo lo que hay antes, sin el fotograma.
uint64_t keyOf(const Node& node, const NodeType& type, const CookContext& context,
               const std::map<NodeId, uint64_t>& inputKeys) {
    Hasher h;
    h.add(std::string_view(node.type));
    for (const auto& [name, value] : node.params) {
        h.add(std::string_view(name));
        addValue(h, value);
    }
    h.add(uint64_t(node.keys.size()));
    for (const auto& [name, keys] : node.keys) {
        h.add(std::string_view(name));
        h.add(uint64_t(keys.size()));
        for (const Keyframe& k : keys) {
            h.add(uint64_t(k.frame));
            addValue(h, k.value);
        }
    }
    h.add(uint64_t(node.inputs.size()));
    for (NodeId input : node.inputs) h.add(input == kNoNode ? 0 : inputKeys.at(input));
    if (type.externalKey) h.add(type.externalKey(context));
    return h.value();
}

/// Mensaje si falta conectar algo obligatorio; vacío si todo está en orden.
std::string missingInput(const Node& node, const NodeType& type) {
    if (type.variadic) return {};
    for (size_t i = 0; i < type.inputs.size(); ++i)
        if (!type.inputs[i].optional && node.inputs[i] == kNoNode)
            return "Falta conectar la entrada «" + type.inputs[i].label + "»";
    return {};
}

}  // namespace

const Cooker::Entry* Cooker::lookup(uint64_t key) {
    const auto it = index_.find(key);
    if (it == index_.end()) return nullptr;
    entries_.splice(entries_.begin(), entries_, it->second);
    return &entries_.front();
}

void Cooker::store(Entry entry) {
    if (entry.bytes > limit_) return;
    used_ += entry.bytes;
    entries_.push_front(std::move(entry));
    index_[entries_.front().key] = entries_.begin();
    while (used_ > limit_) {
        used_ -= entries_.back().bytes;
        index_.erase(entries_.back().key);
        entries_.pop_back();
    }
}

void Cooker::clearCache() {
    entries_.clear();
    index_.clear();
    simulations_.clear();
    used_ = 0;
}

void Cooker::trimSimulations() {
    // La más reciente se conserva siempre: es la que se está viendo.
    size_t bytes = 0;
    for (auto it = simulations_.begin(); it != simulations_.end();) {
        bytes += it->simulation->byteSize();
        if (it != simulations_.begin() && bytes > limit_) it = simulations_.erase(it);
        else ++it;
    }
}

struct Cooker::Run {
    using GeometryPtr = std::shared_ptr<const Geometry>;

    Cooker& cooker;
    const Graph& graph;
    const std::filesystem::path& baseDir;
    std::stop_token stop;
    CookResult& out;

    struct Info {
        uint64_t key = 0;     ///< Receta, sin el fotograma.
        bool timed = false;   ///< El resultado cambia con el fotograma.
        std::map<int, GeometryPtr> done;
        std::map<int, std::string> warnings;
    };
    std::map<NodeId, Info> infos;

    CookContext context(const ParamMap& params, std::vector<GeometryPtr> inputs, int frame) const {
        return CookContext(params, std::move(inputs), baseDir, stop, {frame, graph.timeline().fps}, graph.scriptsAllowed());
    }

    void prepare(NodeId id) {
        const Node& node = *graph.find(id);
        const NodeType& type = graph.typeOf(node);
        Info& info = infos[id];
        std::map<NodeId, uint64_t> inputKeys;
        info.timed = !node.keys.empty() || type.simulate || (type.usesTime && type.usesTime(node.params));
        for (NodeId input : node.inputs)
            if (input != kNoNode) {
                inputKeys[input] = infos.at(input).key;
                info.timed = info.timed || infos.at(input).timed;
            }
        info.key = keyOf(node, type, context(node.params, {}, 1), inputKeys);
    }

    /// Fotograma en el que hace falta cada entrada, o 0 si no hace falta.
    std::vector<int> inputFrames(const Node& node, int frame) const {
        const NodeType& type = graph.typeOf(node);
        if (!type.spans) return std::vector<int>(node.inputs.size(), frame);
        std::vector<int> frames(node.inputs.size(), 0);
        for (const InputSpan& s : type.spans(context(node.params, {}, frame), node.inputs.size()))
            if (s.input < frames.size() && frame >= s.start && frame < s.start + s.length) frames[s.input] = std::max(1, s.first + frame - s.start);
        return frames;
    }

    std::vector<GeometryPtr> inputsAt(const Node& node, int frame) {
        std::vector<GeometryPtr> inputs;
        const auto frames = inputFrames(node, frame);
        for (size_t i = 0; i < node.inputs.size(); ++i)
            inputs.push_back(node.inputs[i] == kNoNode || frames[i] == 0 ? nullptr : evaluate(node.inputs[i], frames[i]));
        return inputs;
    }

    /// Resultado de un nodo en un fotograma. Lanza CookError si no se puede calcular.
    GeometryPtr evaluate(NodeId id, int frame) {
        Info& info = infos.at(id);
        const int slot = info.timed ? frame : 0;
        if (const auto it = info.done.find(slot); it != info.done.end()) return it->second;
        if (stop.stop_requested()) throw Cancelled{};
        const Node& node = *graph.find(id);
        const NodeType& type = graph.typeOf(node);
        NodeReport& report = out.reports[id];

        Hasher h;
        h.add(info.key);
        if (info.timed) {
            h.add(uint64_t(frame));
            h.add(uint64_t(graph.timeline().fps));
        }
        std::string warnings;
        GeometryPtr geometry;
        report.cached = false;
        if (const Entry* hit = cooker.lookup(h.value())) {
            report.cached = true;
            geometry = hit->geometry;
            warnings = hit->warnings;
        } else {
            const ParamMap params = paramsAt(node, frame);
            auto inputs = inputsAt(node, frame);
            const auto start = std::chrono::steady_clock::now();
            if (type.simulate) {
                SimEntry& sim = simulate(node, type, info.key, frame);
                CookContext c = context(params, std::move(inputs), frame);
                geometry = std::make_shared<const Geometry>(sim.simulation->result(c));
                if (!sim.warnings.empty()) c.warn(sim.warnings);
                warnings = c.warnings();
            } else {
                CookContext c = context(params, std::move(inputs), frame);
                geometry = std::make_shared<const Geometry>(type.cook(c));
                warnings = c.warnings();
            }
            report.milliseconds +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            cooker.store({h.value(), geometry, warnings, geometry->byteSize()});
        }
        // Una simulación larga pasa por muchos fotogramas; solo interesan los últimos.
        if (info.timed && info.done.size() > 2) info.done.erase(info.done.begin());
        info.warnings[slot] = std::move(warnings);
        return info.done[slot] = geometry;
    }

    SimEntry& simulate(const Node& node, const NodeType& type, uint64_t recipe, int frame) {
        Hasher h;
        h.add(recipe);
        h.add(uint64_t(graph.timeline().fps));
        const uint64_t key = h.value();
        auto& all = cooker.simulations_;
        auto it = std::find_if(all.begin(), all.end(), [&](const SimEntry& s) { return s.key == key; });
        if (it == all.end()) {
            const ParamMap params = paramsAt(node, 1);
            CookContext c = context(params, inputsAt(node, 1), 1);
            auto simulation = type.simulate(c);
            all.push_front({key, std::move(simulation), c.warnings(), 1});
        } else {
            all.splice(all.begin(), all, it);
        }
        // Las simulaciones de las que depende esta también se ponen al frente de
        // la lista, así que se guarda la referencia y no la posición.
        SimEntry& sim = all.front();
        while (sim.frames < frame) {
            if (stop.stop_requested()) throw Cancelled{};
            const int next = sim.frames + 1;
            const ParamMap params = paramsAt(node, next);
            CookContext c = context(params, inputsAt(node, next), next);
            try {
                sim.simulation->step(c);
            } catch (...) {
                // A medio paso el estado no es fiable: habrá que empezar de nuevo.
                all.remove_if([&](const SimEntry& s) { return s.key == key; });
                throw;
            }
            ++sim.frames;
            if (cooker.onSimulated) cooker.onSimulated(sim.frames);
        }
        return sim;
    }
};

CookResult Cooker::cook(const Graph& graph, NodeId target, const std::filesystem::path& baseDir, std::stop_token stop,
                        int frame) {
    CookResult result;
    frame = std::max(frame, 1);
    Run run{*this, graph, baseDir, stop, result, {}};
    std::set<NodeId> failed;
    const auto order = graph.upstream(target);
    // De atrás hacia delante: qué nodos hacen falta y en qué fotograma.
    std::map<NodeId, int> wanted{{target, frame}};
    std::map<NodeId, std::vector<int>> asked;
    std::map<NodeId, std::string> problems;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const auto want = wanted.find(*it);
        if (want == wanted.end()) continue;
        const Node& node = *graph.find(*it);
        auto& frames = asked[*it];
        try {
            frames = run.inputFrames(node, want->second);
        } catch (const std::exception& e) {
            frames.assign(node.inputs.size(), 0);
            problems[*it] = e.what();
        }
        for (size_t i = 0; i < frames.size(); ++i)
            if (node.inputs[i] != kNoNode && frames[i] > 0) wanted.try_emplace(node.inputs[i], frames[i]);
    }
    for (NodeId id : order) {
        const Node& node = *graph.find(id);
        NodeReport& report = result.reports[id];
        const auto fail = [&](std::string message) {
            report.state = NodeReport::State::Error;
            report.message = std::move(message);
            failed.insert(id);
        };
        try {
            run.prepare(id);
            const auto want = wanted.find(id);
            if (want == wanted.end()) continue;  // es de otro plano
            if (const auto problem = problems.find(id); problem != problems.end()) {
                fail(problem->second);
                continue;
            }
            const auto& frames = asked[id];
            const auto blocked = [&] {
                for (size_t i = 0; i < node.inputs.size(); ++i)
                    if (frames[i] > 0 && failed.contains(node.inputs[i])) return true;
                return false;
            };
            if (blocked()) {
                report.state = NodeReport::State::Blocked;
                report.message = "Falla un nodo anterior";
                failed.insert(id);
                continue;
            }
            if (auto missing = missingInput(node, graph.typeOf(node)); !missing.empty()) {
                fail(std::move(missing));
                continue;
            }
            const auto geometry = run.evaluate(id, want->second);
            report.points = geometry->pointCount();
            report.prims = geometry->primCount();
            if (geometry->picture) {
                report.width = geometry->picture->width;
                report.height = geometry->picture->height;
            }
            if (auto& w = run.infos[id].warnings[run.infos[id].timed ? want->second : 0]; !w.empty()) {
                report.state = NodeReport::State::Warning;
                report.message = w;
            }
            if (id == target) result.geometry = geometry;
        } catch (const Cancelled&) {
            trimSimulations();
            result.cancelled = true;
            return result;
        } catch (const std::bad_alloc&) {
            fail("No hay memoria suficiente para este resultado");
        } catch (const std::exception& e) {
            fail(e.what());
        }
    }
    // Aunque todo salga de la caché, se informa de hasta dónde está simulado.
    if (result.geometry)
        for (const auto& [id, info] : run.infos) {
            if (!graph.typeOf(*graph.find(id)).simulate) continue;
            Hasher h;
            h.add(info.key);
            h.add(uint64_t(graph.timeline().fps));
            for (const SimEntry& s : simulations_)
                if (s.key == h.value())
                    result.simulatedTo = result.simulatedTo == 0 ? s.frames : std::min(result.simulatedTo, s.frames);
        }
    trimSimulations();
    return result;
}

uint64_t Cooker::recipe(const Graph& graph, NodeId target, const std::filesystem::path& baseDir, int frame) {
    const auto context = [&](const ParamMap& params, int at) { return CookContext(params, {}, baseDir, {}, {at, graph.timeline().fps}, graph.scriptsAllowed()); };
    std::map<NodeId, uint64_t> whole;
    // Lo que hay antes de una simulación cuenta entero: depende de todos los fotogramas anteriores.
    const auto wholeOf = [&](NodeId target) {
        for (NodeId id : graph.upstream(target))
            if (!whole.contains(id)) {
                const Node& node = *graph.find(id);
                whole[id] = keyOf(node, graph.typeOf(node), context(node.params, 1), whole);
            }
        return whole.at(target);
    };
    std::map<std::pair<NodeId, int>, uint64_t> known;
    const auto of = [&](const auto& self, NodeId id, int at) -> uint64_t {
        if (const auto it = known.find({id, at}); it != known.end()) return it->second;
        const Node& node = *graph.find(id);
        const NodeType& type = graph.typeOf(node);
        Hasher h;
        if (type.simulate) {
            h.add(wholeOf(id));
            h.add(uint64_t(at));
            h.add(uint64_t(graph.timeline().fps));
            return known[{id, at}] = h.value();
        }
        const ParamMap params = paramsAt(node, at);
        const CookContext c = context(params, at);
        h.add(std::string_view(node.type));
        for (const auto& [name, value] : params) {
            h.add(std::string_view(name));
            addValue(h, value);
        }
        if (type.externalKey) h.add(type.externalKey(c));
        if (type.spans || (type.usesTime && type.usesTime(node.params))) {
            h.add(uint64_t(at));
            h.add(uint64_t(graph.timeline().fps));
        }
        std::vector<int> frames(node.inputs.size(), type.spans ? 0 : at);
        if (type.spans)
            for (const InputSpan& s : type.spans(c, node.inputs.size()))
                if (s.input < frames.size() && at >= s.start && at < s.start + s.length) frames[s.input] = std::max(1, s.first + at - s.start);
        for (size_t i = 0; i < frames.size(); ++i) h.add(node.inputs[i] == kNoNode || frames[i] == 0 ? uint64_t(0) : self(self, node.inputs[i], frames[i]));
        return known[{id, at}] = h.value();
    };
    return of(of, target, std::max(frame, 1));
}

}  // namespace ff
