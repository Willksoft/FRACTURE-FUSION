#include "main_window.h"

#include "dialogs.h"
#include "ff/files.h"
#include "ff/look.h"
#include "ff/project_io.h"
#include "ff/script.h"
#include "picture_view.h"
#include "properties_panel.h"
#include "render_window.h"
#include "studio_panel.h"
#include "timeline_bar.h"
#include "trust.h"
#include "viewport.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace ff {
namespace {

QString shown(const std::filesystem::path& path) { return QString::fromStdString(toUtf8(path)); }

Graph starterGraph() {
    Graph g;
    g.allowScripts(true);  // el código lo escribe quien usa el programa
    const NodeId box = g.addNode("box", 0, 0);
    g.setParam(box, "size", Vec3(2, 2, 2));
    g.setParam(box, "center", Vec3(0, 1, 0));
    const NodeId fracture = g.addNode("voronoi_fracture", 0, 110), explode = g.addNode("explode", 0, 220);
    g.connect(box, fracture, 0);
    g.connect(fracture, explode, 0);
    g.setName(fracture, "fractura");
    g.setDisplayNode(explode);
    return g;
}

}  // namespace

QString extensionFolder() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/extensiones";
}

MainWindow::MainWindow() {
    scene_ = new NodeScene(editor_, this);
    nodeView_ = new NodeView(editor_, *scene_);
    properties_ = new PropertiesPanel(editor_);
    viewport_ = new Viewport;
    viewport_->setPaint(&paint_);
    pictureView_ = new PictureView;
    views_ = new QStackedWidget;
    views_->addWidget(viewport_);
    views_->addWidget(pictureView_);

    auto* lower = new QSplitter(Qt::Vertical);
    lower->addWidget(properties_);
    lower->addWidget(nodeView_);
    lower->setSizes({420, 480});
    lower->setChildrenCollapsible(false);
    auto* main = new QSplitter(Qt::Horizontal);
    timeline_ = new TimelineBar;
    auto* left = new QWidget;
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);
    leftLayout->addWidget(views_, 1);
    leftLayout->addWidget(timeline_);
    main->addWidget(left);
    studio_ = new StudioPanel(editor_);
    studio_->frame = [this] { return timeline_->frame(); };
    studio_->chosen = [this] {
        const auto ids = scene_->selectedNodes();
        return ids.size() == 1 ? ids[0] : kNoNode;
    };
    side_ = new QTabWidget;
    side_->setDocumentMode(true);
    side_->tabBar()->setDrawBase(false);
    side_->addTab(lower, tr("Nodos"));
    side_->addTab(studio_, tr("Estudio"));
    main->addWidget(side_);
    main->setStretchFactor(0, 1);
    main->setSizes({920, 480});
    main->setChildrenCollapsible(false);
    setCentralWidget(main);

    render_ = new RenderWindow([this] {
        commitTyping();
        return RenderSource{cooking_.busy() ? nullptr : geometry_, viewport_->camera(), editor_.graph(),
                            editor_.graph().displayNode(), editor_.folder(), timeline_->frame()};
    }, this);

    status_ = new QLabel;
    busyLabel_ = new QLabel(tr("Calculando…"));
    busyLabel_->setStyleSheet("color: #ff8a3d;");
    busyLabel_->hide();
    statusBar()->addWidget(status_, 1);
    statusBar()->addPermanentWidget(busyLabel_);
    busyTimer_.setSingleShot(true);
    busyTimer_.setInterval(200);  // los cálculos cortos no hacen parpadear el aviso
    connect(&busyTimer_, &QTimer::timeout, this, [this] { showBusy(); });

    buildMenus();
    connect(&editor_, &Editor::replaced, this, [this] {
        timeline_->setPlaying(false);
        timeline_->setFrame(1);
        timeline_->setSimulated(0);
        frameNext_ = true;
        cookNext_ = true;  // aunque el proyecto sea idéntico al anterior
    });
    connect(&editor_, &Editor::changed, this, [this] {
        updateTitle();
        timeline_->setTimeline(editor_.graph().timeline());
        showKeys();
        showHandles();
        requestCook(std::exchange(cookNext_, false));
    });
    connect(&editor_, &Editor::failed, this, [this](const QString& m) { showProblem(tr("No se puede hacer el cambio"), m); });
    connect(scene_, &NodeScene::currentChanged, this, [this](int node) {
        paint_.setNode(node);
        properties_->setNode(node);
        showReport();
        showKeys();
        showHandles();
        requestCook();  // la máscara solo se enseña mientras se pinta
    });
    connect(pictureView_, &PictureView::handleMoved, this, &MainWindow::moveHandle);
    connect(pictureView_, &PictureView::handleReleased, this, [this] { editor_.endStep(); });
    connect(pictureView_, &PictureView::handleAdded, this, [this](QPointF p) {
        editRoto(tr("Añadir un punto"), [&](Roto& r, int frame, bool animated) { r.insert(frame, animated, Vec2(float(p.x()), float(p.y()))); });
    });
    connect(pictureView_, &PictureView::handleRemoved, this, [this](int i) {
        editRoto(tr("Quitar un punto"), [&](Roto& r, int, bool) { r.remove(size_t(i)); });
    });
    connect(studio_, &StudioPanel::filmReady, this, [this](const Graph& film) {
        if (!confirmDiscard()) return;
        editor_.reset(film, {});
        through_->setChecked(true);
    });
    connect(studio_, &StudioPanel::frameWanted, this, [this](int frame) {
        timeline_->setPlaying(false);
        timeline_->setFrame(frame);
        through_->setChecked(true);
    });
    connect(studio_, &StudioPanel::sceneChanged, this, [this] { frameNext_ = true; });
    timeline_->waiting = [this] { return cooking_.busy(); };
    connect(timeline_, &TimelineBar::frameChanged, this, [this](int frame) {
        properties_->setFrame(frame);
        showHandles();
        requestCook();
    });
    connect(timeline_, &TimelineBar::timelineEdited, this, [this](const Timeline& t) {
        editor_.edit(tr("Cambiar la duración"), [&](Graph& g) { g.setTimeline(t); });
    });
    connect(&cooking_, &CookController::simulated, this, [this](int frame) {
        if (cooking_.busy()) timeline_->setSimulated(frame);
        if (busyLabel_->isVisible()) busyLabel_->setText(tr("Simulando el fotograma %1…").arg(frame));
    });
    connect(properties_, &PropertiesPanel::exportRequested, this, [this](int node) { exportNode(node, false); });
    connect(&cooking_, &CookController::started, this, [this] { if (!busyTimer_.isActive()) busyTimer_.start(); });
    connect(&cooking_, &CookController::finished, this, &MainWindow::onCooked);
    connect(&cooking_, &CookController::exported, this, [this](const QString& file, const QString& error) {
        if (busyLabel_->isVisible()) showBusy();
        if (error.isEmpty()) statusBar()->showMessage(tr("Exportado: %1").arg(file), 6000);
        else showProblem(tr("No se ha podido exportar"), error);
    });
    connect(viewport_, &Viewport::drawingFailed, this, [this](const QString& reason) {
        status_->setText(tr("No se puede dibujar este objeto: %1").arg(reason));
    });
    resize(1400, 900);
    newProject();
}

void MainWindow::showStudio(bool on) { side_->setCurrentIndex(on ? 1 : 0); }

MainWindow::~MainWindow() {
    // Un campo de texto aplica lo escrito al perder el foco, y para eso el
    // proyecto debe seguir vivo. Por eso los paneles se cierran antes que él.
    hide();
    delete render_;
    if (QWidget* field = focusWidget()) field->clearFocus();
    disconnect(scene_, nullptr, nullptr, nullptr);
    delete takeCentralWidget();
    delete scene_;
}

void MainWindow::buildMenus() {
    const auto add = [this](QMenu* menu, const QString& label, const QKeySequence& key, auto fn) {
        QAction* action = menu->addAction(label);
        action->setShortcut(key);
        connect(action, &QAction::triggered, this, [this, fn](bool on) {
            commitTyping();  // ninguna orden debe perder lo que se está escribiendo
            if constexpr (std::is_invocable_v<decltype(fn), bool>) fn(on);
            else fn();
        });
        return action;
    };
    QMenu* file = menuBar()->addMenu(tr("&Archivo"));
    add(file, tr("&Nuevo"), QKeySequence::New, [this] { if (confirmDiscard()) newProject(); });
    add(file, tr("&Abrir…"), QKeySequence::Open, [this] { open(); });
    QMenu* examples = file->addMenu(tr("&Ejemplos"));
    for (const QString& name : QDir(":/ejemplos").entryList(QDir::Files, QDir::Name)) {
        QString label = QFileInfo(name).completeBaseName().replace('-', ' ');
        label[0] = label[0].toUpper();
        add(examples, label, {}, [this, name] { openExample(":/ejemplos/" + name); });
    }
    file->addSeparator();
    add(file, tr("&Guardar"), QKeySequence::Save, [this] { save(); });
    add(file, tr("Guardar &como…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this] { saveAs(); });
    file->addSeparator();
    add(file, tr("&Exportar…"), QKeySequence(Qt::CTRL | Qt::Key_E), [this] { exportNode(editor_.graph().displayNode(), true); });
    add(file, tr("Exportar la a&nimación…"), {}, [this] { exportNode(editor_.graph().displayNode(), true, true); });
    file->addSeparator();
    add(file, tr("&Salir"), QKeySequence(Qt::CTRL | Qt::Key_Q), [this] { close(); });

    QMenu* edit = menuBar()->addMenu(tr("&Editar"));
    undo_ = add(edit, tr("&Deshacer"), QKeySequence::Undo, [this] { editor_.undo(); });
    redo_ = add(edit, tr("&Rehacer"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [this] { editor_.redo(); });
    edit->addSeparator();
    add(edit, tr("Añadir &nodo…\tTab"), {}, [this] { nodeView_->openPalette(nodeView_->viewport()->rect().center()); });
    add(edit, tr("D&uplicar"), QKeySequence(Qt::CTRL | Qt::Key_D), [this] { scene_->duplicateSelected(); });
    add(edit, tr("&Borrar\tSupr"), {}, [this] { scene_->removeSelected(); });
    edit->addSeparator();
    add(edit, tr("Re&calcular"), QKeySequence(Qt::Key_F5), [this] { requestCook(true); });

    QMenu* animation = menuBar()->addMenu(tr("A&nimación"));
    add(animation, tr("&Reproducir o parar"), QKeySequence(Qt::Key_Space), [this] { timeline_->setPlaying(!timeline_->playing()); });
    add(animation, tr("&Principio"), QKeySequence(Qt::Key_Home), [this] { timeline_->setFrame(1); });
    add(animation, tr("Fotograma &anterior"), QKeySequence(Qt::CTRL | Qt::Key_Left), [this] { timeline_->setFrame(timeline_->frame() - 1); });
    add(animation, tr("Fotograma &siguiente"), QKeySequence(Qt::CTRL | Qt::Key_Right), [this] { timeline_->setFrame(timeline_->frame() + 1); });

    QMenu* render = menuBar()->addMenu(tr("&Render"));
    add(render, tr("&Renderizar"), QKeySequence(Qt::Key_F12), [this] {
        render_->show();
        render_->raise();
        render_->start();
    });
    add(render, tr("&Abrir la ventana de render"), {}, [this] { render_->show(); render_->raise(); });

    QMenu* python = menuBar()->addMenu(tr("&Python"));
    add(python, tr("&Permitir el código de este proyecto"), {}, [this] {
        editor_.edit(tr("Permitir el código"), [](Graph& g) { g.allowScripts(true); });
        rememberTrust(editor_.graph());
    });
    add(python, tr("&Abrir la carpeta de extensiones"), {}, [this] {
        const QString folder = extensionFolder();
        if (!QDir().mkpath(folder) || !QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
            showProblem(tr("Extensiones"), tr("No se ha podido abrir %1").arg(folder));
        else statusBar()->showMessage(tr("Las extensiones nuevas se cargan al volver a abrir el programa"), 8000);
    });
    add(python, tr("&Comprobar Python"), {}, [this] {
        const std::string version = pythonVersion();
        QMessageBox::information(this, tr("Python"),
                                 version.empty() ? tr("No se ha encontrado Python 3.8 o posterior. Se puede instalar desde python.org.")
                                                 : tr("Python %1 está listo.").arg(QString::fromStdString(version)));
    });

    QMenu* view = menuBar()->addMenu(tr("&Ver"));
    add(view, tr("&Encuadrar el objeto"), QKeySequence(Qt::CTRL | Qt::Key_F), [this] {
        if (views_->currentWidget() == pictureView_) pictureView_->fit();
        else through_->setChecked(false), viewport_->frame();
    });
    add(view, tr("Encuadrar los &nodos"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), [this] { nodeView_->frameAll(); });
    through_ = add(view, tr("Ver por la &cámara de la escena"), QKeySequence(Qt::Key_F6), [] {});
    through_->setCheckable(true);
    connect(through_, &QAction::toggled, viewport_, &Viewport::lookThrough);
    connect(viewport_, &Viewport::leftCamera, through_, [this] { through_->setChecked(false); });
    view->addSeparator();
    const auto toggle = [&](const QString& label, const QKeySequence& key, bool on, auto fn) {
        add(view, label, key, fn)->setCheckable(true);
        view->actions().last()->setChecked(on);
    };
    toggle(tr("&Rejilla"), QKeySequence(Qt::CTRL | Qt::Key_G), true, [this](bool on) { view_.grid = on; viewport_->setOptions(view_); });
    toggle(tr("&Aristas"), QKeySequence(Qt::CTRL | Qt::Key_L), false, [this](bool on) { view_.wireframe = on; viewport_->setOptions(view_); });
    toggle(tr("Un &color por pieza"), QKeySequence(Qt::CTRL | Qt::Key_K), false, [this](bool on) {
        color_ = on ? ColorMode::Pieces : ColorMode::Material;
        requestCook();
    });

    QMenu* help = menuBar()->addMenu(tr("A&yuda"));
    add(help, tr("&Controles"), QKeySequence(Qt::Key_F1), [this] {
        QMessageBox::information(this, tr("Controles"), tr(
            "<b>Vista 3D</b><br>Girar: arrastrar · Desplazar: botón central o Mayús + arrastrar<br>"
            "Acercar: rueda · Encuadrar: F<br>"
            "Con un nodo «Pintar» seleccionado: arrastrar pinta, con Ctrl borra, y [ y ] cambian el tamaño. Desde el fondo o con Alt se gira la vista<br><br><b>Imagen</b><br>Mover: arrastrar · Acercar: rueda · Verla entera: Ctrl + F<br>"
            "Puntos de «Recorte a mano» y «Seguir un punto»: arrastrarlos<br>Añadir o quitar un punto del recorte: doble clic<br><br><b>Nodos</b><br>Añadir: Tab o botón derecho<br>"
            "Conectar: arrastrar de un círculo a otro<br>Desconectar: soltar el cable en el vacío<br>"
            "Mostrar en la vista 3D: el ojo del nodo, doble clic o V<br>"
            "Desplazar: botón central · Acercar: rueda · Encuadrar: F"));
    });
}

void MainWindow::requestCook(bool force) {
    cooking_.request(editor_.graph(), editor_.graph().displayNode(), editor_.folder(), color_, timeline_->frame(), force, paint_.hiddenAttribute());
}

void MainWindow::showKeys() {
    std::set<int> frames;
    if (const Node* node = editor_.graph().find(scene_->currentNode()))
        for (const auto& [name, keys] : node->keys)
            for (const Keyframe& k : keys) frames.insert(k.frame);
    timeline_->setKeys(std::move(frames));
}

void MainWindow::showHandles() {
    PictureHandles handles;
    const Node* node = editor_.graph().find(scene_->currentNode());
    if (node && node->type == "image_roto") {
        try {
            const Roto roto = Roto::parse(std::get<std::string>(node->params.at("shape")));
            const auto points = std::get<bool>(node->params.at("animate")) ? roto.at(timeline_->frame()) : roto.keys().front().points;
            for (const Vec2& p : points) handles.points.emplace_back(p.x(), p.y());
            for (const Vec2& p : rotoOutline(points, std::get<bool>(node->params.at("smooth")))) handles.outline.emplace_back(p.x(), p.y());
            handles.editable = true;
        } catch (const CookError&) {
            // El propio nodo explica qué está mal escrito.
        }
    } else if (node && node->type == "image_track" && timeline_->frame() == 1) {
        // Lo que se sigue se elige en el primer fotograma.
        const auto add = [&](const char* name) {
            const Vec3 p = std::get<Vec3>(node->params.at(name));
            handles.points.emplace_back(p.x(), p.y());
        };
        add("point");
        if (std::get<bool>(node->params.at("two"))) add("point2");
    }
    pictureView_->setHandles(std::move(handles));
}

void MainWindow::editRoto(const QString& label, const std::function<void(Roto&, int, bool)>& fn, const std::string& mergeKey) {
    const NodeId id = scene_->currentNode();
    const Node* node = editor_.graph().find(id);
    if (!node || node->type != "image_roto") return;
    try {
        Roto roto = Roto::parse(std::get<std::string>(node->params.at("shape")));
        fn(roto, timeline_->frame(), std::get<bool>(node->params.at("animate")));
        editor_.edit(label, [&](Graph& g) { g.setParam(id, "shape", roto.text()); }, mergeKey);
    } catch (const CookError&) {
        return;  // mientras se dibujaba, el texto ha dejado de entenderse
    }
}

void MainWindow::moveHandle(int index, QPointF point) {
    const NodeId id = scene_->currentNode();
    const Node* node = editor_.graph().find(id);
    if (!node) return;
    const std::string key = std::to_string(id) + ".handle" + std::to_string(index) + "@" + std::to_string(timeline_->frame());
    if (node->type == "image_roto") {
        editRoto(tr("Mover un punto"), [&](Roto& r, int frame, bool animated) {
            auto points = animated ? r.at(frame) : r.keys().front().points;
            if (size_t(index) >= points.size()) return;
            points[size_t(index)] = Vec2(float(point.x()), float(point.y()));
            r.set(frame, animated, std::move(points));
        }, key);
    } else if (node->type == "image_track") {
        const char* name = index == 0 ? "point" : "point2";
        const Vec3 place(float(std::clamp(point.x(), -0.5, 0.5)), float(std::clamp(point.y(), -0.5, 0.5)), 0);
        editor_.edit(tr("Mover un punto"), [&](Graph& g) {
            if (g.find(id)->keys.contains(name)) g.setKey(id, name, timeline_->frame(), place);
            else g.setParam(id, name, place);
        }, key);
    }
}

void MainWindow::onCooked(const CookOutput& output) {
    if (busyLabel_->isVisible()) showBusy();
    scene_->setReports(output.result.reports);
    if (output.mesh && output.result.geometry->picture) {
        pictureView_->setPicture(*output.result.geometry->picture);
        views_->setCurrentWidget(pictureView_);
    } else {
        viewport_->setMesh(output.mesh);
        if (output.mesh) viewport_->setSceneCamera(OrbitCamera::of(SceneSettings::of(*output.result.geometry)));
        // Mientras se corrige un error se sigue en la misma vista.
        if (output.mesh || output.node == kNoNode) views_->setCurrentWidget(viewport_);
        else pictureView_->clear();
    }
    geometry_ = output.mesh ? output.result.geometry : nullptr;
    paint_.setGeometry(geometry_);
    timeline_->setSimulated(output.result.simulatedTo);
    // Un resultado que ya no es el último puede ser del proyecto anterior.
    if (frameNext_ && !cooking_.busy() && output.mesh && output.mesh->bounds.valid()) {
        frameNext_ = false;
        viewport_->frame();
    }
    showReport();

    const Node* node = editor_.graph().find(output.node);
    if (!node) return status_->setText(tr("No se está mostrando ningún nodo"));
    double total = 0;
    for (const auto& [id, report] : output.result.reports)
        if (!report.cached) total += report.milliseconds;
    if (!output.mesh) {
        for (const auto& [id, report] : output.result.reports)
            if (report.state == NodeReport::State::Error)
                return status_->setText(tr("Error: %1").arg(QString::fromStdString(report.message)));
        return status_->setText({});
    }
    const NodeReport& r = output.result.reports.at(output.node);
    const QString name = QString::fromStdString(node->name);
    QString text = r.width ? tr("%1  ·  imagen de %2 × %3").arg(name).arg(r.width).arg(r.height)
                           : tr("%1  ·  %L2 puntos  ·  %L3 caras").arg(name).arg(r.points).arg(r.prims);
    if (output.result.geometry)
        if (const auto* pieces = output.result.geometry->prims.find<int32_t>(attr::piece); pieces && !pieces->empty()) {
            std::vector<int32_t> ids(*pieces);
            std::sort(ids.begin(), ids.end());
            text += tr("  ·  %L1 piezas").arg(std::unique(ids.begin(), ids.end()) - ids.begin());
        }
    status_->setText(text + tr("  ·  %L1 ms").arg(total, 0, 'f', 1));
}

void MainWindow::showBusy() {
    busyLabel_->setText(cooking_.exporting() ? tr("Exportando…") : tr("Calculando…"));
    busyLabel_->setVisible(cooking_.busy() || cooking_.exporting());
}

void MainWindow::commitTyping() {
    // Los campos de texto se aplican al perder el foco; un atajo de teclado no lo quita.
    QWidget* field = focusWidget();
    if (!field || !properties_->isAncestorOf(field)) return;
    if (auto* line = qobject_cast<QLineEdit*>(field)) Q_EMIT line->editingFinished();
    else if (auto* number = qobject_cast<QAbstractSpinBox*>(field)) number->interpretText();
    else if (auto* apply = properties_->findChild<QAbstractButton*>(field->objectName() + ".apply")) apply->click();
}

void MainWindow::showReport() { properties_->setReport(scene_->report(scene_->currentNode())); }

void MainWindow::updateTitle() {
    const auto& path = editor_.path();
    setWindowTitle(tr("%1[*] — FRACTURE-FUSION").arg(path.empty() ? tr("Sin título") : shown(path.filename())));
    const Document& d = editor_.document();
    setWindowModified(d.isModified());
    undo_->setEnabled(d.canUndo());
    redo_->setEnabled(d.canRedo());
    undo_->setText(d.canUndo() ? tr("&Deshacer: %1").arg(QString::fromStdString(d.undoLabel())) : tr("&Deshacer"));
    redo_->setText(d.canRedo() ? tr("&Rehacer: %1").arg(QString::fromStdString(d.redoLabel())) : tr("&Rehacer"));
}

void MainWindow::showProblem(const QString& title, const QString& text) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Ok, this);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

void MainWindow::newProject() {
    editor_.reset(starterGraph(), {});
    scene_->select({editor_.graph().findByName("fractura") ? editor_.graph().findByName("fractura")->id : editor_.graph().displayNode()});
    nodeView_->frameAll();
}

bool MainWindow::openFile(const std::filesystem::path& path, bool trusted) {
    LoadedProject project;
    try {
        project = loadProject(path);
    } catch (const std::exception& e) {
        showProblem(tr("No se ha podido abrir"), QString::fromUtf8(e.what()));
        return false;
    }
    if (!trusted && !isTrusted(project.graph)) {
        QMessageBox box(QMessageBox::Warning, tr("Este proyecto contiene código"),
                        tr("«%1» incluye código Python, que puede hacer en tu equipo lo mismo que cualquier programa.\n\n"
                           "Ejecútalo solo si confías en quien lo ha hecho.").arg(shown(path.filename())),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.setTextFormat(Qt::PlainText);
        box.button(QMessageBox::Yes)->setText(tr("Ejecutar el código"));
        box.button(QMessageBox::No)->setText(tr("Abrir sin ejecutarlo"));
        box.setDefaultButton(QMessageBox::No);
        trusted = box.exec() == QMessageBox::Yes;
        if (trusted) rememberTrust(project.graph);
    } else {
        trusted = true;  // lo que se escriba a partir de ahora es de quien lo ha abierto
    }
    project.graph.allowScripts(trusted);
    editor_.reset(std::move(project.graph), std::filesystem::absolute(path));
    scene_->select({editor_.graph().displayNode()});
    // Una película se ve por sus cámaras.
    const auto& nodes = editor_.graph().nodes();
    through_->setChecked(std::any_of(nodes.begin(), nodes.end(), [](const auto& n) { return n.second.type == "film"; }));
    nodeView_->frameAll();
    if (!project.warnings.empty()) {
        QStringList lines;
        for (const auto& w : project.warnings) lines << QString::fromStdString(w);
        showProblem(tr("Proyecto abierto con avisos"), lines.join('\n'));
    }
    return true;
}

void MainWindow::showExtensionProblems(const std::vector<std::string>& problems) {
    if (problems.empty()) return;
    QStringList lines;
    for (const auto& p : problems) lines << QString::fromStdString(p);
    showProblem(tr("Extensiones que no se han cargado"), lines.join('\n'));
}

bool MainWindow::saveFile(const std::filesystem::path& path) {
    commitTyping();
    try {
        saveProject(editor_.graph(), path);
    } catch (const std::exception& e) {
        showProblem(tr("No se ha podido guardar"), QString::fromUtf8(e.what()));
        return false;
    }
    editor_.markSaved(std::filesystem::absolute(path));
    if (editor_.graph().scriptsAllowed()) rememberTrust(editor_.graph());
    statusBar()->showMessage(tr("Guardado"), 3000);
    return true;
}

bool MainWindow::save() { return editor_.path().empty() ? saveAs() : saveFile(editor_.path()); }

bool MainWindow::saveAs() {
    QString file = QFileDialog::getSaveFileName(this, tr("Guardar proyecto"), shown(editor_.path()), tr("Proyectos (*.ffp)"));
    if (file.isEmpty()) return false;
    file = withSuffix(this, file, "ffp");
    if (file.isEmpty()) return false;
    return saveFile(fromUtf8(file.toStdString()));
}

void MainWindow::open() {
    if (!confirmDiscard()) return;
    const QString file = QFileDialog::getOpenFileName(this, tr("Abrir proyecto"), shown(editor_.folder()), tr("Proyectos (*.ffp)"));
    if (!file.isEmpty()) openFile(fromUtf8(file.toStdString()));
}

void MainWindow::openExample(const QString& resource) {
    if (!confirmDiscard()) return;
    const QTemporaryDir dir;
    const QString copy = dir.filePath("ejemplo.ffp");
    if (!QFile::copy(resource, copy)) return showProblem(tr("No se ha podido abrir"), tr("No se puede escribir en la carpeta temporal."));
    if (openFile(fromUtf8(copy.toStdString()), true)) {
        editor_.reset(editor_.graph(), {});  // es una copia sin guardar
        unpackImages(dir.path());
    }
}

void MainWindow::unpackImages(const QString& opened) {
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/ejemplos/";
    Graph graph = editor_.graph();
    bool changed = false;
    for (const auto& [id, node] : editor_.graph().nodes())
        for (const ParamSpec& p : graph.typeOf(node).params) {
            if (p.type != ParamType::FileOpen) continue;
            QString path = QString::fromStdString(std::get<std::string>(node.params.at(p.name)));
            if (QFileInfo(path).isAbsolute()) path = QDir(opened).relativeFilePath(path);
            if (path.isEmpty() || !QFile::exists(":/ejemplos/" + path)) continue;
            const QString copy = folder + path;
            QDir().mkpath(QFileInfo(copy).path());
            if (!QFile::exists(copy) && !QFile::copy(":/ejemplos/" + path, copy)) continue;
            graph.setParam(id, p.name, copy.toStdString());
            changed = true;
        }
    if (changed) editor_.reset(std::move(graph), {});
}

void MainWindow::exportNode(NodeId id, bool askPath, bool animation) {
    commitTyping();
    const Node* node = editor_.graph().find(id);
    if (!node) return showProblem(tr("Exportar"), tr("No se está mostrando ningún nodo."));
    std::filesystem::path file;
    if (!askPath) {
        file = fromUtf8(std::get<std::string>(node->params.at("path")));
        if (file.empty()) askPath = true;
        else if (file.is_relative()) {
            if (editor_.folder().empty())
                return showProblem(tr("Exportar"), tr("Guarda antes el proyecto o elige una ruta completa."));
            file = editor_.folder() / file;
        }
    }
    if (askPath) {
        const QString chosen = askExportFile(this, tr("Exportar"), {}, id == editor_.graph().displayNode() ? geometry_ && geometry_->picture
                                                                                           : node->type == "image_write");
        if (chosen.isEmpty()) return;
        file = fromUtf8(chosen.toStdString());
    }
    if (animation) cooking_.exportMesh(editor_.graph(), id, editor_.folder(), file, 1, editor_.graph().timeline().last);
    else cooking_.exportMesh(editor_.graph(), id, editor_.folder(), file, timeline_->frame());
}

bool MainWindow::confirmDiscard() {
    commitTyping();
    if (!editor_.document().isModified()) return true;
    QMessageBox box(QMessageBox::Question, tr("Cambios sin guardar"), tr("¿Quieres guardar los cambios antes de continuar?"),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    box.button(QMessageBox::Save)->setText(tr("Guardar"));
    box.button(QMessageBox::Discard)->setText(tr("No guardar"));
    box.button(QMessageBox::Cancel)->setText(tr("Cancelar"));
    box.setDefaultButton(QMessageBox::Save);
    switch (box.exec()) {
        case QMessageBox::Save: return save();
        case QMessageBox::Discard: return true;
        default: return false;
    }
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (shown_) return;
    shown_ = true;
    // Hasta ahora no se conocía el tamaño real de cada panel.
    QTimer::singleShot(0, this, [this] {
        nodeView_->frameAll();
        viewport_->frame();
    });
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (cooking_.exporting()) {
        QMessageBox box(QMessageBox::Question, tr("Exportación en curso"),
                        tr("Se está exportando un archivo. Si cierras ahora, no se guardará."),
                        QMessageBox::Discard | QMessageBox::Cancel, this);
        box.button(QMessageBox::Discard)->setText(tr("Cerrar igualmente"));
        box.button(QMessageBox::Cancel)->setText(tr("Esperar"));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Discard) return event->ignore();
    }
    if (!confirmDiscard()) return event->ignore();
    render_->close();
    event->accept();
}

}  // namespace ff
