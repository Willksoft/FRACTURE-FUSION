#include "picture_view.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace ff {

PictureView::PictureView(QWidget* parent) : QWidget(parent) { setMinimumSize(320, 240); }

void PictureView::setPicture(const Picture& picture) {
    const Image im = picture.image();
    image_ = QImage(im.rgba.data(), im.width, im.height, im.width * 4, QImage::Format_RGBA8888).copy();
    // Tras corregir un error se conserva el encuadre.
    if (image_.size() != framed_) fit();
    framed_ = image_.size();
    update();
}

void PictureView::clear() {
    image_ = {};
    update();
}

void PictureView::fit() {
    zoom_ = 1;
    offset_ = {};
    update();
}

double PictureView::scale() const {
    if (image_.isNull()) return 1;
    return zoom_ * std::min(double(width()) / image_.width(), double(height()) / image_.height());
}

void PictureView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x17, 0x18, 0x1b));
    if (image_.isNull()) return;
    const double s = scale();
    const QRectF target = frame();
    if (image_.hasAlphaChannel()) {
        // Cuadrícula detrás de lo transparente.
        static const QPixmap tile = [] {
            QPixmap t(24, 24);
            t.fill(QColor(0x3a, 0x3c, 0x42));
            QPainter q(&t);
            q.fillRect(0, 0, 12, 12, QColor(0x2c, 0x2e, 0x33));
            q.fillRect(12, 12, 12, 12, QColor(0x2c, 0x2e, 0x33));
            return t;
        }();
        p.drawTiledPixmap(target.intersected(QRectF(rect())), tile);
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, s < 2);  // muy de cerca se ven los píxeles
    p.drawImage(target, image_);

    p.setRenderHint(QPainter::Antialiasing);
    if (!handles_.outline.empty()) {
        QPolygonF line;
        for (const QPointF& q : handles_.outline) line << toView(q);
        // Una línea clara sobre otra oscura se ve encima de cualquier imagen.
        p.setPen(QPen(QColor(0, 0, 0, 160), 3.5));
        p.drawPolygon(line);
        p.setPen(QPen(QColor(0xff, 0x8a, 0x3d), 1.5));
        p.drawPolygon(line);
    }
    for (size_t i = 0; i < handles_.points.size(); ++i) {
        p.setPen(QPen(QColor(0, 0, 0, 200), 1.5));
        p.setBrush(int(i) == dragged_ ? QColor(0xff, 0x8a, 0x3d) : QColor(0xff, 0xff, 0xff));
        p.drawEllipse(toView(handles_.points[i]), 5, 5);
    }
}

QRectF PictureView::frame() const {
    const QSizeF size = QSizeF(image_.size()) * scale();
    return {QPointF((width() - size.width()) / 2, (height() - size.height()) / 2) + offset_, size};
}

QPointF PictureView::toView(const QPointF& point) const {
    const QRectF f = frame();
    return {f.x() + (0.5 + point.x()) * f.width(), f.y() + (0.5 - point.y()) * f.height()};
}

QPointF PictureView::toImage(const QPointF& at) const {
    const QRectF f = frame();
    return {(at.x() - f.x()) / f.width() - 0.5, 0.5 - (at.y() - f.y()) / f.height()};
}

int PictureView::handleAt(const QPointF& at) const {
    if (image_.isNull()) return -1;
    int best = -1;
    double nearest = 10;
    for (size_t i = 0; i < handles_.points.size(); ++i)
        if (const double d = QLineF(toView(handles_.points[i]), at).length(); d < nearest) nearest = d, best = int(i);
    return best;
}

void PictureView::setHandles(PictureHandles handles) {
    if (handles == handles_) return;
    handles_ = std::move(handles);
    if (dragged_ >= int(handles_.points.size())) dragged_ = -1;
    update();
}

void PictureView::wheelEvent(QWheelEvent* event) {
    const double before = zoom_;
    zoom_ = std::clamp(zoom_ * std::pow(1.0015, event->angleDelta().y()), 0.1, 200.0);
    // Lo que está bajo el puntero no se mueve.
    const QPointF at = event->position() - QPointF(width(), height()) / 2;
    offset_ = at - (at - offset_) * (zoom_ / before);
    update();
}

void PictureView::mousePressEvent(QMouseEvent* event) {
    last_ = event->position();
    dragged_ = event->button() == Qt::LeftButton ? handleAt(last_) : -1;
    if (dragged_ >= 0) grip_ = toView(handles_.points[size_t(dragged_)]) - last_;
    update();
}

void PictureView::mouseReleaseEvent(QMouseEvent*) {
    if (std::exchange(dragged_, -1) >= 0) Q_EMIT handleReleased();
    update();
}

void PictureView::mouseMoveEvent(QMouseEvent* event) {
    if (!event->buttons()) return;
    if (dragged_ >= 0) {
        Q_EMIT handleMoved(dragged_, toImage(event->position() + grip_));
        return;
    }
    offset_ += event->position() - last_;
    last_ = event->position();
    update();
}

void PictureView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!handles_.editable || image_.isNull()) return fit();
    if (const int i = handleAt(event->position()); i >= 0) Q_EMIT handleRemoved(i);
    else Q_EMIT handleAdded(toImage(event->position()));
}

}  // namespace ff
