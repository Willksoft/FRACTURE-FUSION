#include "node_scene.h"

#include "node_palette.h"
#include "theme.h"

#include <QGraphicsItem>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>
#include <cmath>

namespace ff {
namespace {

constexpr double kWidth = 184, kHeight = 48, kSocket = 5.5, kGrab = 16;

QPainterPath wirePath(QPointF from, QPointF to) {
    const double bend = std::clamp(std::abs(to.y() - from.y()) * 0.5 + std::abs(to.x() - from.x()) * 0.15, 25.0, 140.0);
    QPainterPath path(from);
    path.cubicTo(from + QPointF(0, bend), to - QPointF(0, bend), to);
    return path;
}

int socketCount(const Graph& graph, const Node& node) {
    return int(node.inputs.size()) + (graph.typeOf(node).variadic ? 1 : 0);  // siempre queda una libre
}

}  // namespace

class NodeItem : public QGraphicsItem {
public:
    NodeItem(NodeScene& scene, NodeId id) : scene_(scene), id(id) {
        setFlags(ItemIsMovable | ItemIsSelectable);
        setZValue(1);
    }

    QRectF body() const { return {0, 0, kWidth, kHeight}; }
    QRectF boundingRect() const override { return body().adjusted(-8, -10, 8, 10); }
    QPainterPath shape() const override {
        QPainterPath path;
        path.addRoundedRect(body(), 7, 7);
        return path;
    }
    QPointF displayCenter() const { return {kWidth - 20, kHeight / 2}; }
    QPointF socket(int slot, int count) const {
        return slot < 0 ? QPointF(kWidth / 2, kHeight) : QPointF(kWidth * (slot + 1) / (count + 1), 0);
    }

    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        const Graph& graph = scene_.editor_.graph();
        const Node* node = graph.find(id);
        if (!node) return;
        const NodeType& type = graph.typeOf(*node);
        const NodeReport* report = scene_.report(id);
        const QColor color = theme::categoryColor(type.category);
        const auto state = report ? report->state : NodeReport::State::Ok;

        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(0, 0, 0, 70));
        p->drawRoundedRect(body().translated(0, 3), 7, 7);
        p->setBrush(theme::raised);
        p->drawRoundedRect(body(), 7, 7);
        p->save();
        p->setClipPath(shape());
        p->fillRect(QRectF(0, 0, 5, kHeight), color);
        p->restore();

        QColor edge = theme::border;
        if (state == NodeReport::State::Error) edge = theme::error;
        else if (state == NodeReport::State::Warning) edge = theme::warning;
        if (isSelected()) edge = theme::text;
        p->setPen(QPen(edge, isSelected() || state == NodeReport::State::Error ? 2 : 1.2));
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(body(), 7, 7);

        QFont font = p->font();
        font.setPixelSize(13);
        font.setBold(true);
        p->setFont(font);
        p->setPen(theme::text);
        const QRectF nameArea(15, 7, kWidth - 54, 18);
        p->drawText(nameArea, Qt::AlignVCenter,
                    QFontMetrics(font).elidedText(QString::fromStdString(node->name), Qt::ElideRight, int(nameArea.width())));
        font.setBold(false);
        font.setPixelSize(11);
        p->setFont(font);
        QString detail = QString::fromStdString(type.label);
        p->setPen(theme::muted);
        if (state == NodeReport::State::Error) {
            detail = QObject::tr("Error");
            p->setPen(theme::error);
        } else if (state == NodeReport::State::Warning) {
            detail = QObject::tr("Aviso");
            p->setPen(theme::warning);
        } else if (state == NodeReport::State::Blocked) {
            detail = QObject::tr("Esperando a otro nodo");
        } else if (report && !report->cached && report->milliseconds >= 0.1) {
            detail += QString(" · %1 ms").arg(QString::number(report->milliseconds, 'f', report->milliseconds < 10 ? 1 : 0));
        }
        p->drawText(QRectF(15, 25, kWidth - 54, 16), Qt::AlignVCenter, detail);

        // Botón que muestra este nodo en la vista 3D: un ojo.
        const bool shown = graph.displayNode() == id;
        const QPointF c = displayCenter();
        p->setPen(QPen(shown ? theme::accent : theme::border.lighter(130), 1.6));
        p->setBrush(Qt::NoBrush);
        QPainterPath eye(c - QPointF(9, 0));
        eye.quadTo(c - QPointF(0, 10), c + QPointF(9, 0));
        eye.quadTo(c + QPointF(0, 10), c - QPointF(9, 0));
        p->drawPath(eye);
        p->setBrush(shown ? theme::accent : theme::border.lighter(130));
        p->setPen(Qt::NoPen);
        p->drawEllipse(c, 2.8, 2.8);

        const int count = socketCount(graph, *node);
        p->setPen(QPen(theme::canvas, 1.5));
        for (int slot = -1; slot < count; ++slot) {
            const bool used = slot < 0 || (slot < int(node->inputs.size()) && node->inputs[size_t(slot)] != kNoNode);
            p->setBrush(used ? color : theme::border.lighter(150));
            p->drawEllipse(socket(slot, count), kSocket, kSocket);
        }
    }

private:
    NodeScene& scene_;

public:
    const NodeId id;
};

NodeScene::NodeScene(Editor& editor, QObject* parent) : QGraphicsScene(parent), editor_(editor) {
    // Espacio fijo: así la vista no salta al mover nodos cerca del borde.
    setSceneRect(-20000, -20000, 40000, 40000);
    connect(&editor, &Editor::replaced, this, [this] {
        wire_.reset();
        reports_.clear();
        clearSelection();
    });
    connect(&editor, &Editor::changed, this, &NodeScene::sync);
    connect(this, &QGraphicsScene::selectionChanged, this, [this] {
        if (!syncing_) notifySelection();
    });
    sync();
}

void NodeScene::sync() {
    syncing_ = true;
    const Graph& graph = editor_.graph();
    for (auto it = items_.begin(); it != items_.end();) {
        if (graph.find(it->first)) {
            ++it;
            continue;
        }
        delete it->second;
        it = items_.erase(it);
    }
    for (const auto& [id, node] : graph.nodes()) {
        NodeItem*& item = items_[id];
        if (!item) {
            item = new NodeItem(*this, id);
            addItem(item);
        }
        item->setPos(double(node.x), double(node.y));
    }
    std::erase_if(reports_, [&](const auto& entry) { return !graph.find(entry.first); });
    refreshReports();
    syncing_ = false;
    notifySelection();
}

void NodeScene::refreshReports() {
    for (const auto& [id, item] : items_) {
        const Node* node = editor_.graph().find(id);
        if (!node) continue;
        QString tip = QString::fromStdString(editor_.graph().typeOf(*node).description);
        if (const NodeReport* r = report(id); r && !r->message.empty()) tip = QString::fromStdString(r->message);
        item->setToolTip(tip.toHtmlEscaped());
    }
    update();
}

void NodeScene::notifySelection() {
    const NodeId now = currentNode();
    if (now == announced_) return;
    announced_ = now;
    Q_EMIT currentChanged(now);
}

void NodeScene::setReports(const std::map<NodeId, NodeReport>& reports) {
    reports_ = reports;
    // Sin tocar las posiciones: puede haber un nodo a medio arrastrar.
    refreshReports();
}

const NodeReport* NodeScene::report(NodeId id) const {
    const auto it = reports_.find(id);
    return it == reports_.end() ? nullptr : &it->second;
}

std::vector<NodeId> NodeScene::selectedNodes() const {
    std::vector<NodeId> ids;
    for (const auto& [id, item] : items_)
        if (item->isSelected()) ids.push_back(id);
    return ids;
}

NodeId NodeScene::currentNode() const {
    const auto ids = selectedNodes();
    return ids.size() == 1 ? ids[0] : kNoNode;
}

void NodeScene::select(const std::vector<NodeId>& ids) {
    syncing_ = true;
    for (const auto& [id, item] : items_) item->setSelected(std::find(ids.begin(), ids.end(), id) != ids.end());
    syncing_ = false;
    notifySelection();
}

QPointF NodeScene::socketPosition(Socket socket) const {
    const Node* node = editor_.graph().find(socket.node);
    const auto it = items_.find(socket.node);
    if (!node || it == items_.end()) return {};
    return it->second->pos() + it->second->socket(socket.slot, socketCount(editor_.graph(), *node));
}

QRectF NodeScene::nodeRect(NodeId id) const {
    const auto it = items_.find(id);
    return it == items_.end() ? QRectF() : it->second->body().translated(it->second->pos());
}

QPointF NodeScene::displayButton(NodeId id) const {
    const auto it = items_.find(id);
    return it == items_.end() ? QPointF() : it->second->pos() + it->second->displayCenter();
}

NodeId NodeScene::addNode(const std::string& type, QPointF position, NodeId from) {
    NodeId id = kNoNode;
    editor_.edit(tr("Añadir nodo"), [&](Graph& g) {
        id = g.addNode(type, float(position.x() - kWidth / 2), float(position.y() - kHeight / 2));
        // Si continúa lo que se está viendo, se pasa a ver el resultado nuevo.
        if (from != kNoNode && g.connect(from, id, 0) && g.displayNode() == from) g.setDisplayNode(id);
    });
    if (id != kNoNode) select({id});
    return id;
}

void NodeScene::removeSelected() {
    const auto ids = selectedNodes();
    if (ids.empty()) return;
    editor_.edit(tr("Borrar"), [&](Graph& g) {
        for (NodeId id : ids) g.removeNode(id);
    });
}

void NodeScene::duplicateSelected() {
    std::vector<NodeId> copies;
    editor_.edit(tr("Duplicar"), [&](Graph& g) { copies = g.duplicate(selectedNodes(), 40, 40); });
    if (!copies.empty()) select(copies);
}

void NodeScene::display(NodeId id) {
    if (id != kNoNode) editor_.edit(tr("Mostrar nodo"), [&](Graph& g) { g.setDisplayNode(id); });
}

NodeItem* NodeScene::itemAt(QPointF position) const {
    for (QGraphicsItem* item : items(position))
        if (auto* node = dynamic_cast<NodeItem*>(item)) return node;
    return nullptr;
}

Socket NodeScene::socketAt(QPointF position, bool wantOutput) const {
    Socket best;
    double nearest = kGrab;
    for (const auto& [id, node] : editor_.graph().nodes()) {
        const int count = wantOutput ? 0 : socketCount(editor_.graph(), node);
        for (int slot = wantOutput ? -1 : 0; slot < std::max(count, wantOutput ? 0 : count); ++slot) {
            const double distance = QLineF(position, socketPosition({id, slot})).length();
            if (distance < nearest) {
                nearest = distance;
                best = {id, slot};
            }
        }
    }
    return best;
}

Socket NodeScene::dropTarget(QPointF position) const {
    const Graph& graph = editor_.graph();
    const bool fromOutput = wire_->fixed.isOutput();
    if (const Socket closest = socketAt(position, !fromOutput)) return closest;
    const NodeItem* item = itemAt(position);
    if (!item || item->id == wire_->fixed.node) return {};
    if (!fromOutput) return {item->id, -1};
    // Soltar sobre el cuerpo del nodo usa su primera entrada libre.
    const Node& node = *graph.find(item->id);
    const int count = socketCount(graph, node);
    for (int slot = 0; slot < count; ++slot)
        if (slot >= int(node.inputs.size()) || node.inputs[size_t(slot)] == kNoNode) return {item->id, slot};
    return count > 0 ? Socket{item->id, 0} : Socket{};
}

void NodeScene::finishWire(const Wire& wire, QPointF position) {
    const Socket target = dropTarget(position);
    if (target) {
        const Socket output = wire.fixed.isOutput() ? wire.fixed : target;
        const Socket input = wire.fixed.isOutput() ? target : wire.fixed;
        if (wire.detached && wire.detached.node == input.node && wire.detached.slot == input.slot) return;
        editor_.edit(tr("Conectar"), [&](Graph& g) {
            // Primero se conecta: si no es posible, el cable anterior se queda como estaba.
            if (g.connect(output.node, input.node, size_t(input.slot)) && wire.detached)
                g.disconnect(wire.detached.node, size_t(wire.detached.slot));
        });
    } else if (wire.detached) {
        editor_.edit(tr("Desconectar"), [&](Graph& g) { g.disconnect(wire.detached.node, size_t(wire.detached.slot)); });
    } else if (wire.fixed.isOutput()) {
        Q_EMIT wireDropped(wire.fixed.node, position);
    }
}

void NodeScene::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        const QPointF p = event->scenePos();
        for (const auto& [id, item] : items_)
            if (QLineF(p, displayButton(id)).length() < 12 && itemAt(p) == item) {
                display(id);
                event->accept();
                return;
            }
        const Socket output = socketAt(p, true), input = socketAt(p, false);
        const bool useOutput = output && (!input || QLineF(p, socketPosition(output)).length() <=
                                                        QLineF(p, socketPosition(input)).length());
        if (useOutput) {
            wire_ = Wire{output, {}, p};
        } else if (input) {
            const Node& node = *editor_.graph().find(input.node);
            const NodeId source = input.slot < int(node.inputs.size()) ? node.inputs[size_t(input.slot)] : kNoNode;
            wire_ = source == kNoNode ? Wire{input, {}, p} : Wire{{source, -1}, input, p};
        }
        if (wire_) {
            event->accept();
            update();
            return;
        }
    }
    QGraphicsScene::mousePressEvent(event);
}

void NodeScene::mouseMoveEvent(QGraphicsSceneMouseEvent* event) {
    if (!wire_) {
        QGraphicsScene::mouseMoveEvent(event);
        if (event->buttons() & Qt::LeftButton) update();  // los cables siguen a los nodos
        return;
    }
    wire_->end = event->scenePos();
    wire_->moved = wire_->moved || (event->screenPos() - event->buttonDownScreenPos(Qt::LeftButton)).manhattanLength() > 4;
    update();
}

void NodeScene::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
    if (wire_) {
        const Wire wire = *wire_;
        if (wire.moved) finishWire(wire, event->scenePos());
        wire_.reset();
        update();
        return;
    }
    QGraphicsScene::mouseReleaseEvent(event);
    editor_.edit(tr("Mover"), [&](Graph& g) {
        for (const auto& [id, item] : items_)
            if (g.find(id)) g.setPosition(id, float(item->x()), float(item->y()));
    });
}

void NodeScene::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) {
    if (const NodeItem* item = itemAt(event->scenePos())) display(item->id);
}

void NodeScene::drawBackground(QPainter* p, const QRectF& rect) {
    p->fillRect(rect, theme::canvas);
    const double scale = p->worldTransform().m11();
    if (scale > 0.35) {
        constexpr double step = 26;
        std::vector<QPointF> dots;
        for (double x = std::floor(rect.left() / step) * step; x < rect.right(); x += step)
            for (double y = std::floor(rect.top() / step) * step; y < rect.bottom(); y += step) dots.emplace_back(x, y);
        p->setPen(QPen(theme::canvasDot, 2));
        p->drawPoints(dots.data(), int(dots.size()));
    }
    p->setRenderHint(QPainter::Antialiasing);
    for (const auto& [id, node] : editor_.graph().nodes())
        for (size_t slot = 0; slot < node.inputs.size(); ++slot) {
            if (node.inputs[slot] == kNoNode) continue;
            if (wire_ && wire_->detached.node == id && wire_->detached.slot == int(slot)) continue;
            const QColor color = theme::categoryColor(editor_.graph().typeOf(*editor_.graph().find(node.inputs[slot])).category);
            p->setPen(QPen(color.darker(115), 2.4));
            p->setBrush(Qt::NoBrush);
            p->drawPath(wirePath(socketPosition({node.inputs[slot], -1}), socketPosition({id, int(slot)})));
        }
}

void NodeScene::drawForeground(QPainter* p, const QRectF&) {
    if (!wire_) return;
    p->setRenderHint(QPainter::Antialiasing);
    const Socket target = dropTarget(wire_->end);
    QColor color = theme::text;
    QPointF end = wire_->end;
    if (target) {
        const Socket& output = wire_->fixed.isOutput() ? wire_->fixed : target;
        const Socket& input = wire_->fixed.isOutput() ? target : wire_->fixed;
        color = editor_.graph().canConnect(output.node, input.node, size_t(input.slot)) ? theme::good : theme::error;
        end = socketPosition(target);
    }
    p->setPen(QPen(color, 2.6));
    p->setBrush(Qt::NoBrush);
    const QPointF start = socketPosition(wire_->fixed);
    p->drawPath(wire_->fixed.isOutput() ? wirePath(start, end) : wirePath(end, start));
}

NodeView::NodeView(Editor& editor, NodeScene& scene, QWidget* parent)
    : QGraphicsView(&scene, parent), editor_(editor), scene_(scene) {
    setFrameShape(QFrame::NoFrame);
    setRenderHint(QPainter::Antialiasing);
    setDragMode(QGraphicsView::RubberBandDrag);
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(&scene, &NodeScene::wireDropped, this,
            [this](int from, QPointF position) { openPalette(mapFromScene(position), from); });
}

void NodeView::frameAll() {
    QRectF all;
    for (const auto& [id, node] : editor_.graph().nodes()) all |= scene_.nodeRect(id);
    resetTransform();
    if (all.isNull()) {
        centerOn(0, 0);
        return;
    }
    all.adjust(-40, -40, 40, 40);
    const double scale = std::min({1.0, viewport()->width() / all.width(), viewport()->height() / all.height()});
    this->scale(std::max(scale, 0.15), std::max(scale, 0.15));
    centerOn(all.center());
}

void NodeView::openPalette(QPoint position, NodeId from) {
    auto* palette = new NodePalette(editor_.graph().registry(), from != kNoNode, this);
    const QPointF where = mapToScene(position);
    connect(palette, &NodePalette::chosen, this, [this, where, from](const QString& type) {
        NodeId source = from;
        QPointF at = where;
        const NodeType* info = editor_.graph().registry().find(type.toStdString());
        // Con un nodo seleccionado, el nuevo se coloca debajo y conectado a él.
        if (source == kNoNode && scene_.currentNode() != kNoNode && info && (!info->inputs.empty() || info->variadic)) {
            source = scene_.currentNode();
            at = scene_.nodeRect(source).center() + QPointF(0, 110);
        }
        scene_.addNode(type.toStdString(), at, source);
    });
    palette->openAt(viewport()->mapToGlobal(position));
}

bool NodeView::event(QEvent* event) {
    // Tab cambia el foco antes de llegar a keyPressEvent; aquí abre la paleta.
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Tab) {
        const QPoint mouse = viewport()->mapFromGlobal(QCursor::pos());
        openPalette(viewport()->rect().contains(mouse) ? mouse : viewport()->rect().center());
        return true;
    }
    return QGraphicsView::event(event);
}

void NodeView::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_Delete:
        case Qt::Key_Backspace: scene_.removeSelected(); break;
        case Qt::Key_F: frameAll(); break;
        case Qt::Key_V: scene_.display(scene_.currentNode()); break;
        default: QGraphicsView::keyPressEvent(event);
    }
}

void NodeView::wheelEvent(QWheelEvent* event) {
    const double factor = std::pow(1.0015, event->angleDelta().y());
    const double current = transform().m11(), wanted = std::clamp(current * factor, 0.15, 2.5);
    scale(wanted / current, wanted / current);
}

void NodeView::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        panFrom_ = event->pos();
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() == Qt::RightButton) return;  // no debe perderse la selección
    QGraphicsView::mousePressEvent(event);
}

void NodeView::mouseMoveEvent(QMouseEvent* event) {
    if (panFrom_) {
        const QPoint delta = event->pos() - *panFrom_;
        panFrom_ = event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void NodeView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        panFrom_.reset();
        unsetCursor();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
}

void NodeView::contextMenuEvent(QContextMenuEvent* event) { openPalette(event->pos()); }

}  // namespace ff
