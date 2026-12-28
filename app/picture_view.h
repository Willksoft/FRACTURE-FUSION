#pragma once

#include "ff/picture.h"

#include <QImage>
#include <QWidget>

#include <vector>

namespace ff {

/// Puntos que se arrastran sobre la imagen. Van en partes del ancho y del alto,
/// desde el centro y con la Y hacia arriba.
struct PictureHandles {
    std::vector<QPointF> points;
    std::vector<QPointF> outline;  ///< Línea cerrada que se dibuja con ellos. Puede faltar.
    bool editable = false;         ///< El doble clic añade puntos y los quita.
    bool operator==(const PictureHandles&) const = default;
};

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

    void setHandles(PictureHandles handles);
    const PictureHandles& handles() const { return handles_; }
    /// Lugar de la ventana en el que está un punto de la imagen.
    QPointF toView(const QPointF& point) const;

Q_SIGNALS:
    void handleMoved(int index, QPointF point);
    void handleReleased();
    void handleAdded(QPointF point);
    void handleRemoved(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    double scale() const;  ///< Píxeles de pantalla por píxel de la imagen.
    QRectF frame() const;  ///< Lugar de la imagen en la ventana.
    QPointF toImage(const QPointF& at) const;
    int handleAt(const QPointF& at) const;  ///< -1 si no hay ninguno cerca.

    QImage image_;
    QSize framed_;  ///< Tamaño de la última imagen, aunque ya no se vea.
    double zoom_ = 1;  ///< 1: la imagen entera.
    QPointF offset_, last_;
    PictureHandles handles_;
    int dragged_ = -1;
    QPointF grip_;  ///< Del puntero al centro del punto que se arrastra.
};

}  // namespace ff
