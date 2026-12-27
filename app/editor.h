#pragma once

#include "ff/document.h"

#include <QObject>

namespace ff {

/// Proyecto abierto. Todas las partes de la ventana lo cambian a través de
/// esta clase y se enteran de los cambios de las demás por sus señales.
class Editor : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    const Graph& graph() const { return document_.graph(); }
    const Document& document() const { return document_; }

    /// Aplica un cambio que se puede deshacer. Devuelve falso si no cambia nada.
    bool edit(const QString& label, const std::function<void(Graph&)>& fn, const std::string& mergeKey = {});
    void endStep() { document_.endStep(); }
    void undo();
    void redo();

    /// Sustituye el proyecto abierto. Una ruta vacía indica que aún no se ha guardado.
    void reset(Graph graph, const std::filesystem::path& path);
    void markSaved(const std::filesystem::path& path);
    const std::filesystem::path& path() const { return path_; }
    std::filesystem::path folder() const { return path_.empty() ? std::filesystem::path() : path_.parent_path(); }

Q_SIGNALS:
    void changed();
    void replaced();  ///< Hay otro proyecto abierto. Llega antes que changed().
    void failed(const QString& message);

private:
    Document document_;
    std::filesystem::path path_;
};

}  // namespace ff
