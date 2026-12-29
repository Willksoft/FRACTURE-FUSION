#pragma once

#include "ff/graph.h"
#include "ff/render/path_tracer.h"

#include <QImage>
#include <QWidget>

#include <filesystem>
#include <functional>
#include <thread>

class QCheckBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSpinBox;

namespace ff {

/// Lo que se está viendo en la ventana principal.
struct RenderSource {
    std::shared_ptr<const Geometry> geometry;  ///< nullptr si no hay nada o aún se está calculando.
    OrbitCamera camera;
    Graph graph;
    NodeId node = kNoNode;
    std::filesystem::path folder;
    int frame = 1;
};

/// Render final: la imagen se va afinando a la vista mientras se sigue trabajando.
class RenderWindow : public QWidget {
    Q_OBJECT
public:
    explicit RenderWindow(std::function<RenderSource()> source, QWidget* parent = nullptr);
    ~RenderWindow() override;

    void start();
    void stop();
    /// Guarda una imagen numerada por fotograma. `file` da la carpeta y el nombre.
    void startAnimation(const std::filesystem::path& file, int first, int last);
    bool running() const { return running_; }
    const QImage& image() const { return image_; }

Q_SIGNALS:
    void ended();

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void launch(std::function<void(std::stop_token, std::stop_token)> work);
    void post(std::function<void()> fn);
    void showImage(const Image& image);
    void finish(const QString& text, bool failed);
    void saveImage();
    void askAnimation();
    void refresh();

    std::function<RenderSource()> source_;
    QSpinBox *width_, *height_, *samples_;
    QCheckBox *denoise_, *gpu_;
    QPushButton *start_, *save_, *animation_;
    QProgressBar* progress_;
    QLabel *picture_, *status_;
    QImage image_;
    bool running_ = false;
    std::stop_source closing_;  ///< Ya nadie verá la imagen: no hay que terminarla.
    std::jthread thread_;
};

}  // namespace ff
