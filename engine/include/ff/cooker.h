#pragma once

#include "ff/graph.h"

#include <list>
#include <unordered_map>

namespace ff {

struct NodeReport {
    enum class State { Ok, Warning, Error, Blocked };  ///< Blocked: falla algo de lo que depende.
    State state = State::Ok;
    std::string message;
    double milliseconds = 0;
    bool cached = false;
    size_t points = 0, prims = 0;
};

struct CookResult {
    std::shared_ptr<const Geometry> geometry;  ///< nullptr si hubo un error o se canceló.
    std::map<NodeId, NodeReport> reports;
    bool cancelled = false;
};

/// Calcula nodos y recuerda sus resultados.
///
/// Cada resultado se identifica por el tipo de nodo, sus valores y los
/// resultados de sus entradas. Un cambio solo recalcula lo que depende de él, y
/// volver a un valor anterior es inmediato mientras quepa en la caché.
///
/// No es seguro llamar a `cook` desde varios hilos a la vez.
class Cooker {
public:
    static constexpr size_t kDefaultCacheBytes = size_t(512) << 20;

    explicit Cooker(size_t cacheBytes = kDefaultCacheBytes) : limit_(cacheBytes) {}

    CookResult cook(const Graph& graph, NodeId target, const std::filesystem::path& baseDir = {},
                    std::stop_token stop = {});

    size_t cacheByteSize() const { return used_; }
    void clearCache();

private:
    struct Entry {
        uint64_t key;
        std::shared_ptr<const Geometry> geometry;
        std::string warnings;
        size_t bytes;
    };

    const Entry* lookup(uint64_t key);
    void store(Entry entry);

    size_t limit_, used_ = 0;
    std::list<Entry> entries_;  ///< De más a menos reciente.
    std::unordered_map<uint64_t, std::list<Entry>::iterator> index_;
};

}  // namespace ff
