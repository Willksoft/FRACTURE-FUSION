#include "editor.h"

namespace ff {

bool Editor::edit(const QString& label, const std::function<void(Graph&)>& fn, const std::string& mergeKey) {
    try {
        if (!document_.edit(label.toStdString(), fn, mergeKey)) return false;
    } catch (const std::exception& e) {
        Q_EMIT failed(QString::fromUtf8(e.what()));
        return false;
    }
    Q_EMIT changed();
    return true;
}

void Editor::undo() {
    if (!document_.canUndo()) return;
    document_.undo();
    Q_EMIT changed();
}

void Editor::redo() {
    if (!document_.canRedo()) return;
    document_.redo();
    Q_EMIT changed();
}

void Editor::reset(Graph graph, const std::filesystem::path& path) {
    document_ = Document(std::move(graph));
    path_ = path;
    Q_EMIT replaced();
    Q_EMIT changed();
}

void Editor::markSaved(const std::filesystem::path& path) {
    path_ = path;
    document_.markSaved();
    Q_EMIT changed();
}

}  // namespace ff
