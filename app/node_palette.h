#pragma once

#include "ff/node_type.h"

#include <QFrame>

class QLineEdit;
class QListWidget;

namespace ff {

/// Lista de nodos con buscador para añadir uno.
class NodePalette : public QFrame {
    Q_OBJECT
public:
    NodePalette(const Registry& registry, bool onlyWithInputs, QWidget* parent = nullptr);
    void openAt(QPoint globalPosition);

Q_SIGNALS:
    void chosen(const QString& typeId);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void fill(const QString& filter);
    void accept();

    const Registry& registry_;
    bool onlyWithInputs_;
    QLineEdit* search_;
    QListWidget* list_;
};

}  // namespace ff
