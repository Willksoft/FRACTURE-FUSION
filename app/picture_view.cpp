#include "picture_view.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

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
    const QSizeF size = QSizeF(image_.size()) * s;
    const QRectF target(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2) + offset_, size);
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
}

void PictureView::wheelEvent(QWheelEvent* event) {
    const double before = zoom_;
    zoom_ = std::clamp(zoom_ * std::pow(1.0015, event->angleDelta().y()), 0.1, 200.0);
    // Lo que está bajo el puntero no se mueve.
    const QPointF at = event->position() - QPointF(width(), height()) / 2;
    offset_ = at - (at - offset_) * (zoom_ / before);
    update();
}

void PictureView::mousePressEvent(QMouseEvent* event) { last_ = event->position(); }

void PictureView::mouseMoveEvent(QMouseEvent* event) {
    if (!event->buttons()) return;
    offset_ += event->position() - last_;
    last_ = event->position();
    update();
}

void PictureView::mouseDoubleClickEvent(QMouseEvent*) { fit(); }

}  // namespace ff
