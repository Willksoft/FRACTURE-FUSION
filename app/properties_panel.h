#pragma once

#include "editor.h"
#include "ff/cooker.h"

#include <QWidget>

class QLabel;
class QScrollArea;

namespace ff {

/// Muestra los valores de un nodo. Los controles salen de la descripción de
/// cada parámetro y llevan su nombre en `objectName`.
class PropertiesPanel : public QWidget {
    Q_OBJECT
public:
    explicit PropertiesPanel(Editor& editor, QWidget* parent = nullptr);

    void setNode(int node);
    void setReport(const NodeReport* report);

Q_SIGNALS:
    void exportRequested(int node);

private:
    void rebuild();
    void refresh();
    QWidget* makeControl(const ParamSpec& spec);
    void change(const ParamSpec& spec, ParamValue value);

    Editor& editor_;
    NodeId node_ = kNoNode;
    std::string builtType_;
    std::vector<std::function<void(const Node&)>> refreshers_;
    bool refreshing_ = false;
    QScrollArea* scroll_;
    QLabel* report_;
};

}  // namespace ff
