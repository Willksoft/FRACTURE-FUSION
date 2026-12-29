#pragma once

#include "ff/bvh.h"
#include "ff/render/scene_renderer.h"

#include <QVulkanInstance>
#include <QWidget>

#include <optional>

class QLabel;
class QStackedLayout;

namespace ff {

/// Forma de la imagen al mirar por la cámara: la de un televisor.
inline constexpr float kFilmAspect = 16.f / 9;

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

    /// La que se está usando: la de la escena o la libre.
    const OrbitCamera& camera() const { return throughScene() ? *sceneCamera_ : camera_; }
    /// Cámara de la escena que se muestra, si tiene.
    void setSceneCamera(const std::optional<OrbitCamera>& camera);
    /// Mira por la cámara de la escena. Al mover la vista se vuelve a la libre desde el mismo sitio.
    void lookThrough(bool on);
    bool throughScene() const { return through_ && sceneCamera_; }
    bool available() const { return view_ != nullptr; }
    QString problem() const;

Q_SIGNALS:
    /// Un objeto no cabe en la tarjeta gráfica. La vista sigue activa para el siguiente.
    void drawingFailed(const QString& reason);
    /// Se ha movido la vista mientras se miraba por la cámara de la escena.
    void leftCamera();

private:
    friend class VulkanView;
    void fail(const QString& reason);
    OrbitCamera& freeCamera();
    ViewOptions options() const;

    std::unique_ptr<QVulkanInstance> instance_;
    VulkanView* view_ = nullptr;  ///< Es de container_.
    QWidget* container_ = nullptr;
    QStackedLayout* stack_;
    QLabel* message_;
    PaintTool* paint_ = nullptr;
    OrbitCamera camera_;
    std::optional<OrbitCamera> sceneCamera_;
    bool through_ = false;
    ViewOptions options_;
    std::shared_ptr<const RenderMesh> mesh_;
};

}  // namespace ff
