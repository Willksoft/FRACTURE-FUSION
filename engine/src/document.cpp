#include "ff/document.h"

namespace ff {

Document::Document(Graph graph) { steps_.push_back({std::move(graph), {}, {}}); }

bool Document::edit(std::string label, const std::function<void(Graph&)>& fn, std::string mergeKey) {
    Graph changed = graph();
    fn(changed);
    if (changed == graph()) return false;

    steps_.erase(steps_.begin() + std::ptrdiff_t(current_) + 1, steps_.end());
    if (saved_ != kNever && saved_ > current_) saved_ = kNever;
    if (Step& top = steps_[current_]; current_ > 0 && !mergeKey.empty() && top.mergeKey == mergeKey) {
        top.graph = std::move(changed);
        return true;
    }
    steps_.push_back({std::move(changed), std::move(label), std::move(mergeKey)});
    ++current_;
    if (steps_.size() > kMaxSteps) {
        steps_.erase(steps_.begin());
        --current_;
        if (saved_ != kNever) saved_ = saved_ == 0 ? kNever : saved_ - 1;
    }
    return true;
}

void Document::undo() {
    if (!canUndo()) return;
    endStep();
    --current_;
    endStep();
}

void Document::redo() {
    if (!canRedo()) return;
    ++current_;
    endStep();
}

void Document::markSaved() {
    endStep();
    saved_ = current_;
}

}  // namespace ff
