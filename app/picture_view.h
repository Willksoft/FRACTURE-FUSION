#pragma once

#include "ff/picture.h"

#include <QImage>
#include <QWidget>

namespace ff {

/// Muestra una imagen. Rueda para acercar, arrastrar para mover y doble clic para verla entera.
class PictureView : public QWidget {
    Q_OBJECT
public:
    explicit PictureView(QWidget* parent = nullptr);

    /// Conserva el encuadre si la nueva tiene el mismo tamaño, para comparar cambios.
    void setPicture(const Picture& picture);
    void clear();
    void fit();
    const QImage& image() const { return image_; }
    double zoom() const { return zoom_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    double scale() const;  ///< Píxeles de pantalla por píxel de la imagen.

    QImage image_;
    QSize framed_;  ///< Tamaño de la última imagen, aunque ya no se vea.
    double zoom_ = 1;  ///< 1: la imagen entera.
    QPointF offset_, last_;
};

}  // namespace ff
