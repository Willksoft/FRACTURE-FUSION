#include "ff/cooker.h"

#include "hash.h"

#include <chrono>
#include <new>

namespace ff {
namespace {

uint64_t keyOf(const Node& node, const NodeType& type, const CookContext& context,
               const std::map<NodeId, uint64_t>& inputKeys) {
    Hasher h;
    h.add(std::string_view(node.type));
    for (const auto& [name, value] : node.params) {
        h.add(std::string_view(name));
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
    used_ = 0;
}

CookResult Cooker::cook(const Graph& graph, NodeId target, const std::filesystem::path& baseDir,
                        std::stop_token stop) {
    CookResult result;
    std::map<NodeId, std::shared_ptr<const Geometry>> done;
    std::map<NodeId, uint64_t> keys;

    for (NodeId id : graph.upstream(target)) {
        if (stop.stop_requested()) {
            result.cancelled = true;
            return result;
        }
        const Node& node = *graph.find(id);
        const NodeType& type = graph.typeOf(node);
        NodeReport& report = result.reports[id];
        const auto fail = [&](std::string message) {
            report.state = NodeReport::State::Error;
            report.message = std::move(message);
        };

        std::vector<std::shared_ptr<const Geometry>> inputs;
        bool blocked = false;
        for (NodeId input : node.inputs) {
            inputs.push_back(input == kNoNode ? nullptr : done[input]);
            blocked = blocked || (input != kNoNode && !inputs.back());
        }
        if (blocked) {
            report.state = NodeReport::State::Blocked;
            report.message = "Falla un nodo anterior";
            continue;
        }
        if (auto missing = missingInput(node, type); !missing.empty()) {
            fail(std::move(missing));
            continue;
        }

        CookContext context(node.params, std::move(inputs), baseDir, stop);
        try {
            const uint64_t key = keys[id] = keyOf(node, type, context, keys);
            std::string warnings;
            if (const Entry* hit = lookup(key)) {
                report.cached = true;
                done[id] = hit->geometry;
                warnings = hit->warnings;
            } else {
                const auto start = std::chrono::steady_clock::now();
                const auto geometry = std::make_shared<const Geometry>(type.cook(context));
                report.milliseconds =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                done[id] = geometry;
                warnings = context.warnings();
                store({key, geometry, warnings, geometry->byteSize()});
            }
            report.points = done[id]->pointCount();
            report.prims = done[id]->primCount();
            if (!warnings.empty()) {
                report.state = NodeReport::State::Warning;
                report.message = std::move(warnings);
            }
        } catch (const Cancelled&) {
            result.cancelled = true;
            return result;
        } catch (const std::bad_alloc&) {
            fail("No hay memoria suficiente para este resultado");
        } catch (const std::exception& e) {
            fail(e.what());
        }
    }
    if (const auto it = done.find(target); it != done.end()) result.geometry = it->second;
    return result;
}

}  // namespace ff
