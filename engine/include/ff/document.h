#pragma once

#include "ff/graph.h"

#include <functional>

namespace ff {

/// Proyecto abierto: el grafo actual y su historial para deshacer.
class Document {
public:
    explicit Document(Graph graph = Graph());

    const Graph& graph() const { return steps_[current_].graph; }

    /// Aplica un cambio como un paso que se puede deshacer. Si `fn` lanza una
    /// excepción, no cambia nada. Los cambios seguidos con la misma `mergeKey`,
    /// como los de arrastrar un control, cuentan como un solo paso.
    /// Devuelve falso si el cambio no altera el grafo.
    bool edit(std::string label, const std::function<void(Graph&)>& fn, std::string mergeKey = {});

    /// Da por terminado el paso en curso: el siguiente cambio será otro paso.
    void endStep() { steps_[current_].mergeKey.clear(); }

    bool canUndo() const { return current_ > 0; }
    bool canRedo() const { return current_ + 1 < steps_.size(); }
    std::string undoLabel() const { return canUndo() ? steps_[current_].label : std::string(); }
    std::string redoLabel() const { return canRedo() ? steps_[current_ + 1].label : std::string(); }
    void undo();
    void redo();

    bool isModified() const { return saved_ != current_; }
    void markSaved();

private:
    static constexpr size_t kMaxSteps = 500;
    static constexpr size_t kNever = size_t(-1);

    struct Step {
        Graph graph;
        std::string label;
        std::string mergeKey;
    };
    std::vector<Step> steps_;
    size_t current_ = 0;
    size_t saved_ = 0;
};

}  // namespace ff
