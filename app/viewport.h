#pragma once

#include "ff/bvh.h"
#include "ff/render/scene_renderer.h"

#include <QVulkanInstance>
#include <QWidget>

class QLabel;
class QStackedLayout;

namespace ff {

class VulkanView;
class PaintTool;

/// Vista 3D. Si el equipo no tiene Vulkan, muestra la explicación en su lugar.
class Viewport : public QWidget {
    Q_OBJECT
public:
    explicit Viewport(QWidget* parent = nullptr);
    ~Viewport() override;

    void setMesh(std::shared_ptr<const RenderMesh> mesh);
    void setOptions(const ViewOptions& options);
    void frame();
    /// Pincel que se usa al arrastrar sobre la malla. Debe vivir más que la vista.
    void setPaint(PaintTool* paint) { paint_ = paint; }
    /// Rayo que sale de la cámara por un lugar de la ventana.
    Ray rayAt(const QPointF& at) const;

    const OrbitCamera& camera() const { return camera_; }
    bool available() const { return view_ != nullptr; }
    QString problem() const;

Q_SIGNALS:
    /// Un objeto no cabe en la tarjeta gráfica. La vista sigue activa para el siguiente.
    void drawingFailed(const QString& reason);

private:
    friend class VulkanView;
    void fail(const QString& reason);

    std::unique_ptr<QVulkanInstance> instance_;
    VulkanView* view_ = nullptr;  ///< Es de container_.
    QWidget* container_ = nullptr;
    QStackedLayout* stack_;
    QLabel* message_;
    PaintTool* paint_ = nullptr;
    OrbitCamera camera_;
    ViewOptions options_;
    std::shared_ptr<const RenderMesh> mesh_;
};

}  // namespace ff
