#pragma once

#include "editor.h"
#include "ff/cooker.h"

#include <optional>

#include <QGraphicsScene>
#include <QGraphicsView>

namespace ff {

class NodeItem;

/// Una entrada o una salida de un nodo.
struct Socket {
    NodeId node = kNoNode;
    int slot = -1;  ///< -1 es la salida.
    bool isOutput() const { return slot < 0; }
    explicit operator bool() const { return node != kNoNode; }
};

/// Dibuja el grafo y convierte los gestos del ratón en cambios del proyecto.
class NodeScene : public QGraphicsScene {
    Q_OBJECT
public:
    explicit NodeScene(Editor& editor, QObject* parent = nullptr);

    void setReports(const std::map<NodeId, NodeReport>& reports);
    const NodeReport* report(NodeId id) const;

    std::vector<NodeId> selectedNodes() const;
    /// El nodo seleccionado, o ninguno si hay varios.
    NodeId currentNode() const;
    void select(const std::vector<NodeId>& ids);

    QPointF socketPosition(Socket socket) const;
    QRectF nodeRect(NodeId id) const;
    QPointF displayButton(NodeId id) const;

    /// Añade un nodo centrado en ese punto. Si `from` es una salida, la conecta.
    NodeId addNode(const std::string& type, QPointF position, NodeId from = kNoNode);
    void removeSelected();
    void duplicateSelected();
    void display(NodeId id);

Q_SIGNALS:
    void currentChanged(int node);
    /// Se ha soltado un cable de salida en el vacío: hay que elegir un nodo.
    void wireDropped(int from, QPointF position);

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void drawForeground(QPainter* painter, const QRectF& rect) override;

private:
    friend class NodeItem;
    struct Wire {
        Socket fixed;       ///< Extremo que no se mueve.
        Socket detached;    ///< Entrada de la que se ha soltado un cable ya existente.
        QPointF end;
        bool moved = false;
    };
    void sync();
    void refreshReports();
    Socket socketAt(QPointF position, bool wantOutput) const;
    NodeItem* itemAt(QPointF position) const;
    /// Entrada donde acabaría el cable si se soltara en este punto.
    Socket dropTarget(QPointF position) const;
    void finishWire(const Wire& wire, QPointF position);
    void notifySelection();

    Editor& editor_;
    std::map<NodeId, NodeItem*> items_;
    std::map<NodeId, NodeReport> reports_;
    std::optional<Wire> wire_;
    NodeId announced_ = kNoNode;
    bool syncing_ = false;
};

class NodeView : public QGraphicsView {
    Q_OBJECT
public:
    NodeView(Editor& editor, NodeScene& scene, QWidget* parent = nullptr);
    void frameAll();
    void openPalette(QPoint viewPosition, NodeId from = kNoNode);

protected:
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    Editor& editor_;
    NodeScene& scene_;
    std::optional<QPoint> panFrom_;
};

}  // namespace ff
