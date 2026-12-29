#pragma once

#include "cook_controller.h"
#include "ff/render/scene_renderer.h"
#include "ff/roto.h"
#include "node_scene.h"
#include "paint_tool.h"

#include <QMainWindow>
#include <QTimer>

class QLabel;
class QStackedWidget;
class QTabWidget;

namespace ff {

/// Donde cada persona pone sus nodos en Python.
QString extensionFolder();

class PropertiesPanel;
class StudioPanel;
class RenderWindow;
class TimelineBar;
class PictureView;
class Viewport;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    void newProject();
    /// `trusted`: el código que traiga se ejecuta sin preguntar.
    bool openFile(const std::filesystem::path& path, bool trusted = false);
    /// Avisa de las extensiones que no se han podido cargar.
    void showExtensionProblems(const std::vector<std::string>& problems);
    bool saveFile(const std::filesystem::path& path);

    Editor& editor() { return editor_; }
    NodeScene& scene() { return *scene_; }
    NodeView& nodeView() { return *nodeView_; }
    PropertiesPanel& properties() { return *properties_; }
    PictureView& pictureView() { return *pictureView_; }
    Viewport& viewport() { return *viewport_; }
    TimelineBar& timeline() { return *timeline_; }
    RenderWindow& renderWindow() { return *render_; }
    StudioPanel& studio() { return *studio_; }
    /// Enseña el panel para hacer películas sin tocar los nodos.
    void showStudio(bool on = true);
    PaintTool& paint() { return paint_; }
    CookController& cooking() { return cooking_; }

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void buildMenus();
    void requestCook(bool force = false);
    void onCooked(const CookOutput& output);
    void showReport();
    void showBusy();
    void showKeys();
    /// Puntos del nodo seleccionado que se mueven sobre la imagen.
    void showHandles();
    void moveHandle(int index, QPointF point);
    /// Cambia el contorno del nodo de recorte seleccionado.
    void editRoto(const QString& label, const std::function<void(Roto&, int frame, bool animated)>& fn, const std::string& mergeKey = {});
    /// Aplica lo que se esté escribiendo en el panel de propiedades.
    void commitTyping();
    void updateTitle();
    /// Pregunta qué hacer con los cambios sin guardar. Falso si se cancela.
    bool confirmDiscard();
    bool save();
    bool saveAs();
    void open();
    void openExample(const QString& resource);
    /// Los ejemplos van dentro del programa: copia fuera las imágenes que usan.
    void unpackImages(const QString& opened);
    void exportNode(NodeId node, bool askPath, bool animation = false);
    void showProblem(const QString& title, const QString& text);

    Editor editor_;
    CookController cooking_;
    PaintTool paint_{editor_};
    NodeScene* scene_;
    NodeView* nodeView_;
    PropertiesPanel* properties_;
    Viewport* viewport_;
    PictureView* pictureView_;  ///< Ocupa el lugar de la vista 3D cuando el resultado es una imagen.
    QStackedWidget* views_;
    StudioPanel* studio_;
    QTabWidget* side_;
    QAction* through_ = nullptr;
    TimelineBar* timeline_;
    RenderWindow* render_;
    std::shared_ptr<const Geometry> geometry_;  ///< Lo último que se ha calculado, para el render final.
    QLabel *status_, *busyLabel_;
    QAction *undo_, *redo_;
    QTimer busyTimer_;
    ColorMode color_ = ColorMode::Material;
    ViewOptions view_;
    bool frameNext_ = true;
    bool shown_ = false;
    bool cookNext_ = false;
};

}  // namespace ff
