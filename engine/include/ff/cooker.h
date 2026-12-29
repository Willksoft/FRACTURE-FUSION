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
    int width = 0, height = 0;  ///< Si el resultado es una imagen.
};

struct CookResult {
    std::shared_ptr<const Geometry> geometry;  ///< nullptr si hubo un error o se canceló.
    std::map<NodeId, NodeReport> reports;
    bool cancelled = false;
    /// Último fotograma ya simulado, o 0 si no interviene ninguna simulación.
    int simulatedTo = 0;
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
                    std::stop_token stop = {}, int frame = 1);

    /// Identifica todo lo que interviene en un fotograma, sin calcularlo: si no cambia,
    /// el resultado tampoco. En una película, solo cuentan los planos que se ven en él.
    static uint64_t recipe(const Graph& graph, NodeId target, const std::filesystem::path& baseDir, int frame);

    size_t cacheByteSize() const { return used_; }
    void clearCache();

    /// Se llama en el hilo de cálculo tras simular cada fotograma.
    std::function<void(int frame)> onSimulated = {};

private:
    struct Entry {
        uint64_t key;
        std::shared_ptr<const Geometry> geometry;
        std::string warnings;
        size_t bytes;
    };

    /// Una simulación en marcha, con todos los fotogramas calculados hasta ahora.
    struct SimEntry {
        uint64_t key;
        std::unique_ptr<Simulation> simulation;
        std::string warnings;
        int frames = 1;
    };
    struct Run;  ///< Estado de una llamada a cook().

    const Entry* lookup(uint64_t key);
    void store(Entry entry);

    void trimSimulations();

    size_t limit_, used_ = 0;
    std::list<SimEntry> simulations_;  ///< De más a menos reciente.
    std::list<Entry> entries_;  ///< De más a menos reciente.
    std::unordered_map<uint64_t, std::list<Entry>::iterator> index_;
};

}  // namespace ff
