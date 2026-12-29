// Usa la ventana de verdad, con ratón y teclado simulados.
#include "dialogs.h"
#include "main_window.h"
#include "node_palette.h"
#include "picture_view.h"
#include "properties_panel.h"
#include "render_window.h"
#include "studio_panel.h"
#include "ff/mesh_io.h"
#include "timeline_bar.h"
#include "viewport.h"

#include "ff/files.h"
#include "ff/project_io.h"
#include "ff/render/render_nodes.h"

#include <QtTest>
#include <QtWidgets>

using namespace ff;

class AppTest : public QObject {
    Q_OBJECT

    std::unique_ptr<MainWindow> window;

    const Graph& graph() { return window->editor().graph(); }
    NodeScene& scene() { return window->scene(); }
    QWidget* canvas() { return window->nodeView().viewport(); }
    QPoint at(QPointF p) { return window->nodeView().mapFromScene(p); }

    void clear() {
        Graph empty;
        empty.allowScripts(true);
        window->editor().reset(empty, {});
        window->nodeView().resetTransform();
        window->nodeView().centerOn(0, 100);
    }
    void drag(QPointF from, QPointF to) {
        QTest::mousePress(canvas(), Qt::LeftButton, {}, at(from));
        QTest::mouseMove(canvas(), at((from + to) / 2));
        QTest::mouseMove(canvas(), at(to));
        QTest::mouseRelease(canvas(), Qt::LeftButton, {}, at(to));
    }
    template <class T>
    T* control(const char* name) {
        auto* found = window->properties().findChild<T*>(name);
        if (!found) qFatal("Falta el control %s", name);
        return found;
    }
    bool settled() {
        return QTest::qWaitFor([&] { return !window->cooking().busy(); }, 20000);
    }
    /// Pulsa un botón del próximo cuadro de diálogo.
    void answer(QMessageBox::StandardButton button, bool* asked, int delay = 50) {
        QTimer::singleShot(delay, this, [=] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                *asked = true;
                box->button(button)->click();
            }
        });
    }

private Q_SLOTS:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        registerRenderNodes();
    }
    void editsPythonCode() {
        clear();
        NodeId id = kNoNode;
        window->editor().edit("nodo", [&](Graph& g) {
            id = g.addNode("python");
            g.setDisplayNode(id);
        });
        scene().select({id});
        auto* code = control<QPlainTextEdit>("code");
        code->setPlainText("geo.add_point((1, 2, 3))");
        code->document()->setModified(true);
        // Mover otro valor no borra lo que se está escribiendo.
        control<QDoubleSpinBox>("b")->setValue(0.5);
        QCOMPARE(code->toPlainText(), QString("geo.add_point((1, 2, 3))"));
        QTest::keyClick(code, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(std::get<std::string>(graph().find(id)->params.at("code")), std::string("geo.add_point((1, 2, 3))"));
        window->editor().undo();
        QVERIFY(code->toPlainText().contains("sin("));
    }
    void menusKeepTypedCode() {
        clear();
        NodeId id = kNoNode;
        window->editor().edit("nodo", [&](Graph& g) { id = g.addNode("python"); });
        scene().select({id});
        window->activateWindow();
        auto* code = control<QPlainTextEdit>("code");
        code->setFocus();
        code->setPlainText("pass");
        code->document()->setModified(true);
        for (QAction* action : window->findChildren<QAction*>())
            if (action->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_D)) action->trigger();
        QCOMPARE(graph().nodes().size(), size_t(2));
        for (const auto& [n, node] : graph().nodes()) QCOMPARE(std::get<std::string>(node.params.at("code")), std::string("pass"));
    }
    void asksBeforeRunningForeignCode() {
        QTemporaryDir dir;
        const auto file = fromUtf8(dir.filePath("ajeno.ffp").toStdString());
        Graph foreign;
        const NodeId id = foreign.addNode("python");
        foreign.setParam(id, "code", "x = " + std::to_string(QDateTime::currentMSecsSinceEpoch()));
        saveProject(foreign, file);
        for (const auto button : {QMessageBox::No, QMessageBox::Yes}) {
            bool asked = false;
            answer(button, &asked);
            QVERIFY(window->openFile(file));
            QVERIFY(asked);
            QCOMPARE(graph().scriptsAllowed(), button == QMessageBox::Yes);
            QVERIFY(!window->editor().document().isModified());
        }
        QVERIFY(settled());
        // Ya permitido, o guardado desde aquí, no se vuelve a preguntar.
        QVERIFY(window->openFile(file));
        QVERIFY(graph().scriptsAllowed());
        window->editor().edit("código", [&](Graph& g) { g.setParam(id, "code", "y = " + dir.path().toStdString()); });
        QVERIFY(window->saveFile(file));
        QVERIFY(window->openFile(file));
        QVERIFY(graph().scriptsAllowed());
    }
    void rendersTheFinalImage() {
        RenderWindow& render = window->renderWindow();
        const auto set = [&](const char* name, int value) { render.findChild<QSpinBox*>(name)->setValue(value); };
        set("width", 80), set("height", 50), set("samples", 3);
        QVERIFY(settled());
        QSignalSpy ended(&render, &RenderWindow::ended);
        render.show();
        render.findChild<QPushButton*>("start")->click();
        QVERIFY(ended.wait(20000));
        QCOMPARE(render.image().size(), QSize(80, 50));
        QVERIFY(render.image().pixelColor(40, 25) != render.image().pixelColor(2, 2));

        // Se puede parar y volver a empezar.
        set("samples", 100000);
        render.start();
        QTest::qWait(100);
        QVERIFY(render.running());
        render.stop();
        QVERIFY(ended.wait(20000));
        QVERIFY(!render.running());

        QTemporaryDir dir;
        set("samples", 1);
        render.startAnimation(fromUtf8(dir.filePath("a.png").toStdString()), 1, 3);
        QVERIFY(ended.wait(20000));
        QCOMPARE(QDir(dir.path()).entryList({"*.png"}, QDir::Files).size(), 3);
        render.startAnimation(fromUtf8(dir.filePath("a.avi").toStdString()), 1, 3);
        QVERIFY(ended.wait(20000));
        QCOMPARE(QDir(dir.path()).entryList({"*.avi*"}, QDir::Files), QStringList{"a.avi"});

        // Cerrar el programa a medias no lo bloquea.
        set("samples", 100000);
        render.start();
    }
    void init() {
        window = std::make_unique<MainWindow>();
        window->resize(1400, 900);
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));
    }
    void cleanup() { window.reset(); }

    void abreConAlgoQueVer() {
        QVERIFY(graph().nodes().size() >= 3);
        QVERIFY(!window->editor().document().isModified());
        QVERIFY(settled());
        QCOMPARE(scene().report(graph().displayNode())->state, NodeReport::State::Ok);
    }

    void arrastrarConecta() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0}), noise = scene().addNode("noise", {80, 160});
        drag(scene().socketPosition({box, -1}), scene().socketPosition({noise, 0}));
        QCOMPARE(graph().find(noise)->inputs[0], box);
        // Al revés: de la entrada a la salida.
        window->editor().undo();
        QCOMPARE(graph().find(noise)->inputs[0], kNoNode);
        drag(scene().socketPosition({noise, 0}), scene().socketPosition({box, -1}));
        QCOMPARE(graph().find(noise)->inputs[0], box);
        // Tirar del extremo conectado y soltarlo en el vacío desconecta.
        drag(scene().socketPosition({noise, 0}), {-200, 100});
        QCOMPARE(graph().find(noise)->inputs[0], kNoNode);
    }

    void noSePuedeConectarEnCirculo() {
        clear();
        const NodeId a = scene().addNode("noise", {0, 0}), b = scene().addNode("noise", {0, 150});
        drag(scene().socketPosition({a, -1}), scene().socketPosition({b, 0}));
        QCOMPARE(graph().find(b)->inputs[0], a);
        drag(scene().socketPosition({b, -1}), scene().socketPosition({a, 0}));
        QCOMPARE(graph().find(a)->inputs[0], kNoNode);
    }

    void moverNodosEsUnSoloPaso() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0});
        const float before = graph().find(box)->x;
        drag(scene().nodeRect(box).center(), scene().nodeRect(box).center() + QPointF(90, 40));
        QVERIFY(std::abs(graph().find(box)->x - before - 90) < 2);
        window->editor().undo();
        QCOMPARE(graph().find(box)->x, before);
        QVERIFY(std::abs(scene().nodeRect(box).x() - double(before)) < 1);
    }

    void laPaletaBuscaYAnade() {
        clear();
        window->nodeView().setFocus();
        QTest::keyClick(&window->nodeView(), Qt::Key_Tab);
        auto* palette = window->nodeView().findChild<NodePalette*>();
        QVERIFY(palette);
        QTest::keyClicks(palette->findChild<QLineEdit*>(), "esf");
        QTest::keyClick(palette->findChild<QLineEdit*>(), Qt::Key_Return);
        QCOMPARE(graph().nodes().size(), size_t(1));
        QCOMPARE(graph().nodes().begin()->second.type, std::string("sphere"));
    }

    void borrarYDuplicar() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0});
        const NodeId noise = scene().addNode("noise", {0, 150}, box);
        QCOMPARE(graph().find(noise)->inputs[0], box);
        scene().select({box, noise});
        scene().duplicateSelected();
        QCOMPARE(graph().nodes().size(), size_t(4));
        QCOMPARE(scene().selectedNodes().size(), size_t(2));
        scene().select({box});
        window->nodeView().setFocus();
        QTest::keyClick(&window->nodeView(), Qt::Key_Delete);
        QCOMPARE(graph().nodes().size(), size_t(3));
        window->editor().undo();
        QCOMPARE(graph().find(noise)->inputs[0], box);
    }

    void unControlCambiaElGrafoYSeDeshaceDeUnaVez() {
        clear();
        const NodeId sphere = scene().addNode("sphere", {0, 0});
        scene().select({sphere});
        const auto radius = [&] { return std::get<double>(graph().find(sphere)->params.at("radius")); };
        const double before = radius();
        auto* slider = control<QSlider>("radius.slider");
        slider->setSliderDown(true);
        for (int i = 1; i < 30; ++i) slider->setValue(slider->minimum() + i * 20);
        slider->setSliderDown(false);
        const double after = radius();
        QVERIFY(after != before);
        QVERIFY(std::abs(control<QDoubleSpinBox>("radius")->value() - after) < 1e-4);
        auto* spin = control<QDoubleSpinBox>("radius");
        spin->selectAll();
        QTest::keyClicks(spin, "2,5");  // la coma decimal también vale
        QTest::keyClick(spin, Qt::Key_Return);
        QCOMPARE(radius(), 2.5);
        window->editor().undo();
        QCOMPARE(radius(), after);
        window->editor().undo();
        QCOMPARE(radius(), before);
        QVERIFY(std::abs(control<QDoubleSpinBox>("radius")->value() - before) < 1e-4);
    }

    void todosLosNodosTienenControles() {
        clear();
        for (const auto& type : Registry::builtin().types()) {
            const NodeId id = scene().addNode(type->id, {0, 0});
            const Node before = *graph().find(id);
            scene().select({id});
            for (const ParamSpec& p : type->params)
                QVERIFY2(window->properties().findChild<QWidget*>(QString::fromStdString(p.inView ? p.name + ".clear" : p.name)), p.name.c_str());
            QVERIFY(*graph().find(id) == before);  // mirar un nodo no lo cambia
        }
    }

    void unErrorSeVeEnElNodo() {
        clear();
        const NodeId import = scene().addNode("import_obj", {0, 0});
        scene().select({import});
        window->editor().edit("Ruta", [&](Graph& g) { g.setParam(import, "path", std::string("/no/existe.obj")); });
        QVERIFY(settled());
        QVERIFY(scene().report(import));
        QCOMPARE(scene().report(import)->state, NodeReport::State::Error);
        auto* label = control<QLabel>("report");
        QVERIFY(label->isVisible());
        QVERIFY(label->text().contains("existe.obj"));
    }

    void laVentanaRespondeConCalculosLargos() {
        clear();
        const NodeId sphere = scene().addNode("sphere", {0, 0});
        const NodeId fracture = scene().addNode("voronoi_fracture", {0, 150}, sphere);
        scene().display(fracture);
        QElapsedTimer total;
        total.start();
        qint64 longest = 0;
        for (int i = 0; i < 40; ++i) {
            QElapsedTimer step;
            step.start();
            window->editor().edit("Piezas", [&](Graph& g) {
                g.setParam(sphere, "segments", 400);
                g.setParam(sphere, "rings", 300);
                g.setParam(fracture, "pieces", 4000 + i);
            }, "piezas");
            QCoreApplication::processEvents();
            longest = std::max(longest, step.elapsed());
            QTest::qWait(10);
        }
        QVERIFY2(longest < 250, qPrintable(QString::number(longest)));
        window->editor().edit("Piezas", [&](Graph& g) {
            g.setParam(sphere, "segments", 16);
            g.setParam(sphere, "rings", 8);
            g.setParam(fracture, "pieces", 3);
        });
        // Lo largo se cancela: el último valor llega enseguida.
        QElapsedTimer last;
        last.start();
        QVERIFY(settled());
        QVERIFY2(last.elapsed() < 3000, qPrintable(QString::number(last.elapsed())));
        QVERIFY(scene().report(fracture)->prims < 1000);
    }

    void sinVulkanExplicaElProblema() {
        if (window->viewport().available()) QSKIP("Esta plataforma sí tiene Vulkan");
        QVERIFY(window->viewport().problem().contains("Vulkan"));
        QVERIFY(settled());
        QVERIFY(scene().report(graph().displayNode()));
    }

    void guardarAbrirYProyectoDanado() {
        QTemporaryDir dir;
        const auto file = fromUtf8((dir.path() + "/ñu.ffp").toStdString());
        clear();
        scene().addNode("grid", {10, 20});
        const Graph saved = graph();
        QVERIFY(window->saveFile(file));
        QVERIFY(!window->editor().document().isModified());
        window->newProject();
        QVERIFY(window->openFile(file));
        QVERIFY(graph() == saved);

        const auto bad = fromUtf8((dir.path() + "/malo.ffp").toStdString());
        writeFileSafely(bad, "{\"format\":");
        bool asked = false;
        answer(QMessageBox::Ok, &asked);
        QVERIFY(!window->openFile(bad));
        QVERIFY(asked);
        QVERIFY(graph() == saved);
        QCOMPARE(window->editor().path(), file);
    }

    void alAbrirSeEncuadraElProyectoNuevo() {
        // El resultado del proyecto anterior puede llegar cuando ya hay otro abierto.
        window->newProject();
        clear();
        scene().addNode("sphere", {0, 0});
        const NodeId sphere = graph().displayNode();
        window->editor().edit("Lejos", [&](Graph& g) { g.setParam(sphere, "center", Vec3(50, 0, 0)); });
        QTemporaryDir dir;
        const auto file = fromUtf8((dir.path() + "/lejos.ffp").toStdString());
        QVERIFY(window->saveFile(file));
        window->newProject();
        window->openFile(file);
        QVERIFY(settled());
        QVERIFY(std::abs(window->viewport().camera().target.x() - 50) < 1e-3);
        QCOMPARE(scene().currentNode(), sphere);
    }

    void reabrirConservaLosAvisos() {
        clear();
        const NodeId grid = scene().addNode("grid", {0, 0});
        scene().addNode("voronoi_fracture", {0, 150}, grid);
        const NodeId fracture = graph().displayNode();
        QTemporaryDir dir;
        const auto file = fromUtf8((dir.path() + "/abierta.ffp").toStdString());
        QVERIFY(window->saveFile(file));
        for (int i = 0; i < 2; ++i) {
            QVERIFY(window->openFile(file));
            QVERIFY(settled());
            QVERIFY(scene().report(fracture));
            QCOMPARE(scene().report(fracture)->state, NodeReport::State::Warning);
            QVERIFY(control<QLabel>("report")->isVisible());
        }
    }

    void unResultadoNoInterrumpeElArrastre() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0});
        QVERIFY(settled());
        const QPointF from = scene().nodeRect(box).center(), to = from + QPointF(100, 0);
        QTest::mousePress(canvas(), Qt::LeftButton, {}, at(from));
        QTest::mouseMove(canvas(), at((from + to) / 2));
        QTest::mouseMove(canvas(), at(to));
        scene().setReports({{box, NodeReport{}}});
        QTest::mouseRelease(canvas(), Qt::LeftButton, {}, at(to));
        QVERIFY(std::abs(scene().nodeRect(box).center().x() - to.x()) < 2);
        QVERIFY(std::abs(double(graph().find(box)->x) - scene().nodeRect(box).x()) < 1);
    }

    void anadirLaExtensionNoSobrescribeSinPreguntar() {
        QTemporaryDir dir;
        const QString base = dir.path() + "/piezas";
        QCOMPARE(withSuffix(window.get(), base, "obj"), base + ".obj");
        const QStringList kinds = exportFilter().split(";;");
        QCOMPARE(suffixOf(kinds.at(0)), QString("obj"));
        QCOMPARE(suffixOf(kinds.at(1)), QString("glb"));
        writeFileSafely(fromUtf8((base + ".obj").toStdString()), "importante");
        bool asked = false;
        answer(QMessageBox::No, &asked);
        QCOMPARE(withSuffix(window.get(), base, "obj"), QString());
        QVERIFY(asked);
        // Con la extensión escrita ya ha preguntado el cuadro de diálogo.
        QCOMPARE(withSuffix(window.get(), base + ".obj", "obj"), base + ".obj");
    }

    void cerrarMientrasExportaAvisa() {
        QTemporaryDir dir;
        const auto file = fromUtf8((dir.path() + "/salida.obj").toStdString());
        QSignalSpy spy(&window->cooking(), &CookController::exported);
        window->cooking().exportMesh(graph(), graph().displayNode(), {}, file);
        QVERIFY(window->cooking().exporting());
        bool asked = false;
        answer(QMessageBox::Cancel, &asked);
        QVERIFY(!window->close());
        QVERIFY(asked);
        QVERIFY(spy.count() == 1 || spy.wait(10000));
        QVERIFY(std::filesystem::exists(file));
        QVERIFY(!window->cooking().exporting());
        QVERIFY(window->close());
    }

    void guardarIncluyeLoQueSeEstaEscribiendo() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0});
        window->activateWindow();
        auto* name = control<QLineEdit>("node.name");
        name->setFocus();
        name->selectAll();
        QTest::keyClicks(name, "pared");
        QTemporaryDir dir;
        QVERIFY(window->saveFile(fromUtf8((dir.path() + "/p.ffp").toStdString())));
        QCOMPARE(graph().find(box)->name, std::string("pared"));
        QVERIFY(!window->editor().document().isModified());
    }

    void destruirLaVentanaConUnCampoActivo() {
        clear();
        scene().addNode("box", {0, 0});
        window->activateWindow();
        auto* name = control<QLineEdit>("node.name");
        name->setFocus();
        QTest::keyClicks(name, "abc");
        window.reset();  // el campo pierde el foco durante la destrucción
    }

    void unirSeOfreceAlSoltarUnCable() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0});
        window->nodeView().openPalette({10, 10}, box);
        auto* palette = window->nodeView().findChild<NodePalette*>();
        QVERIFY(palette);
        QTest::keyClicks(palette->findChild<QLineEdit*>(), "unir");
        QTest::keyClick(palette->findChild<QLineEdit*>(), Qt::Key_Return);
        QCOMPARE(graph().nodes().size(), size_t(2));
        QCOMPARE(graph().nodes().rbegin()->second.inputs, std::vector<NodeId>{box});
    }

    /// Caja que cae sobre el suelo.
    NodeId fallingBox() {
        clear();
        const NodeId box = scene().addNode("box", {0, 0}), sim = scene().addNode("rigid_bodies", {0, 150}, box);
        window->editor().edit("Alta", [&](Graph& g) { g.setParam(box, "center", Vec3(0, 5, 0)); });
        scene().display(sim);
        return sim;
    }

    void recorrerLaLineaDeTiempoMueveLaSimulacion() {
        fallingBox();
        QSignalSpy cooked(&window->cooking(), &CookController::finished);
        auto& ruler = window->timeline().ruler();
        QTest::mouseClick(&ruler, Qt::LeftButton, {}, QPoint(int(ruler.xOf(20)), 20));
        QCOMPARE(window->timeline().frame(), 20);
        QVERIFY(settled());
        const auto out = cooked.last()[0].value<CookOutput>();
        QVERIFY(out.result.geometry->bounds().center().y() < 4);
        QCOMPARE(ruler.simulated, 20);
        QVERIFY(!window->editor().document().canUndo() || window->editor().document().undoLabel() == "Alta");
    }

    void reproducirAvanzaVuelveAEmpezarYPara() {
        fallingBox();
        window->editor().edit("Corta", [](Graph& g) { g.setTimeline({6, 60}); });
        QVERIFY(settled());
        std::vector<int> frames;
        connect(&window->timeline(), &TimelineBar::frameChanged, window.get(), [&](int f) { frames.push_back(f); });
        window->timeline().setPlaying(true);
        QVERIFY(QTest::qWaitFor([&] { return frames.size() >= 9; }, 5000));
        window->timeline().setPlaying(false);
        QCOMPARE(frames[0], 2);
        QCOMPARE(frames[4], 6);
        QCOMPARE(frames[5], 1);  // no se salta ninguno
        const size_t count = frames.size();
        QTest::qWait(80);
        QCOMPARE(frames.size(), count);
    }

    void lasClavesAnimanUnValor() {
        clear();
        const NodeId sphere = scene().addNode("sphere", {0, 0});
        scene().select({sphere});
        auto* radius = control<QDoubleSpinBox>("radius");
        QTest::mouseClick(control<QToolButton>("radius.key"), Qt::LeftButton);
        window->timeline().setFrame(11);
        radius->setValue(3);  // con una clave puesta, cambiarlo crea otra
        QCOMPARE(graph().find(sphere)->keys.at("radius").size(), size_t(2));
        window->timeline().setFrame(6);
        QVERIFY(std::abs(radius->value() - 2) < 1e-4);
        QCOMPARE(window->timeline().ruler().keys, (std::set<int>{1, 11}));
        QCOMPARE(graph().find(sphere)->keys.at("radius").size(), size_t(2));  // mirar no añade claves
        window->timeline().setFrame(11);
        QTest::mouseClick(control<QToolButton>("radius.key"), Qt::LeftButton);
        QCOMPARE(graph().find(sphere)->keys.at("radius").size(), size_t(1));
        window->editor().undo();
        QCOMPARE(graph().find(sphere)->keys.at("radius").size(), size_t(2));
    }

    void cambiarLaDuracionSeDeshace() {
        clear();
        auto* last = window->timeline().findChild<QSpinBox*>("timeline.last");
        last->setValue(50);
        QCOMPARE(graph().timeline().last, 50);
        window->timeline().setFrame(50);
        window->editor().undo();
        QCOMPARE(last->value(), 120);
        last->setValue(10);
        QCOMPARE(window->timeline().frame(), 10);
    }

    void cerrarConCambiosPregunta() {
        QVERIFY(window->close());  // sin cambios no pregunta
        window->show();
        scene().addNode("box", {0, 0});
        bool asked = false;
        answer(QMessageBox::Cancel, &asked);
        QVERIFY(!window->close());
        QVERIFY(asked);
        asked = false;
        answer(QMessageBox::Discard, &asked);
        QVERIFY(window->close());
        QVERIFY(asked);
    }

    void unaImagenSeVeEnLugarDeLaVista3D() {
        QVERIFY(settled());
        PictureView& view = window->pictureView();
        QVERIFY(!view.isVisible());
        NodeId color = 0, box = 0;
        window->editor().edit("prueba", [&](Graph& g) {
            box = g.displayNode();
            color = g.addNode("image_color");
            g.setParam(color, "width", 40);
            g.setParam(color, "height", 20);
            g.setDisplayNode(color);
        });
        QVERIFY(settled());
        QTRY_VERIFY(view.isVisible());
        QCOMPARE(view.image().size(), QSize(40, 20));

        // La rueda acerca y el doble clic vuelve a mostrarla entera.
        QWheelEvent wheel(QPointF(50, 50), view.mapToGlobal(QPointF(50, 50)), {}, QPoint(0, 240), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&view, &wheel);
        QVERIFY(view.zoom() > 1.2);
        QTest::mouseDClick(&view, Qt::LeftButton);
        QCOMPARE(view.zoom(), 1.0);

        // Se exporta como imagen y la ventana de render la enseña sin recalcularla.
        QTemporaryDir dir;
        const QString file = dir.filePath("a.png");
        QSignalSpy spy(&window->cooking(), &CookController::exported);
        window->cooking().exportMesh(graph(), color, {}, fromUtf8(file.toStdString()));
        QVERIFY(spy.wait(10000));
        QVERIFY2(spy[0][1].toString().isEmpty(), qPrintable(spy[0][1].toString()));
        QCOMPARE(QImage(file).size(), QSize(40, 20));
        window->renderWindow().start();
        QCOMPARE(window->renderWindow().image().size(), QSize(40, 20));
        QSignalSpy ended(&window->renderWindow(), &RenderWindow::ended);
        window->renderWindow().startAnimation(fromUtf8(dir.filePath("f.png").toStdString()), 1, 2);
        QVERIFY(ended.wait(20000));
        QCOMPARE(QDir(dir.path()).entryList({"f_*.png"}, QDir::Files).size(), 2);

        window->editor().edit("volver", [&](Graph& g) { g.setDisplayNode(box); });
        QVERIFY(settled());
        QTRY_VERIFY(!view.isVisible());

        // Al borrar la imagen que se veía no se queda un panel negro.
        window->editor().edit("imagen", [&](Graph& g) { g.setDisplayNode(color); });
        QVERIFY(settled());
        QTRY_VERIFY(view.isVisible());
        window->editor().edit("borrar", [&](Graph& g) { g.removeNode(color); });
        QVERIFY(settled());
        QTRY_VERIFY(!view.isVisible());
    }
    void elPincelPintaSobreLaMalla() {
        NodeId paint = 0;
        window->editor().edit("prueba", [&](Graph& g) {
            const NodeId sheet = g.addNode("grid");
            g.setParam(sheet, "columns", 40);
            g.setParam(sheet, "rows", 40);
            paint = g.addNode("paint");
            g.connect(sheet, paint, 0);
            g.setDisplayNode(paint);
        });
        QVERIFY(settled());
        PaintTool& brush = window->paint();
        const auto down = [](float x, float z) { return Ray{Vec3(x, 5, z), Vec3(0, -1, 0)}; };
        const auto strokes = [&] { return parseStrokes(std::get<std::string>(graph().find(paint)->params.at("strokes"))); };
        QVERIFY(!brush.press(down(0, 0), false));  // no está seleccionado
        scene().select({paint});
        QVERIFY(settled());
        QVERIFY(!brush.press(down(9, 9), false));  // fuera de la malla se gira la vista
        QVERIFY(std::abs(*brush.apparentSize(down(0, 0)) - 0.15f / 5) < 1e-4f);

        // Un recorrido que se sale y vuelve son dos, y se deshacen juntos.
        QVERIFY(brush.press(down(1.5f, 0), false));
        brush.drag(down(1.9f, 0));
        brush.drag(down(3, 0));
        brush.drag(down(1.9f, 1));
        brush.release();
        QCOMPARE(strokes().size(), size_t(2));
        QVERIFY(strokes()[0].dabs.size() > 3);
        QVERIFY(settled());
        QVERIFY(brush.press(down(0, 0), true));
        brush.release();
        QCOMPARE(strokes().size(), size_t(3));
        QVERIFY(strokes()[2].erase);
        window->editor().undo();
        window->editor().undo();
        QVERIFY(strokes().empty());
        window->editor().redo();
        QCOMPARE(strokes().size(), size_t(2));

        // La máscara se enseña solo mientras se pinta.
        window->editor().edit("máscara", [&](Graph& g) { g.setParam(paint, "kind", std::string("mask")); });
        QVERIFY(settled());
        QCOMPARE(brush.hiddenAttribute(), std::string("mask"));
        const double before = std::get<double>(graph().find(paint)->params.at("radius"));
        brush.scale(2);
        QCOMPARE(std::get<double>(graph().find(paint)->params.at("radius")), before * 2);
        control<QPushButton>("strokes.clear")->click();
        QVERIFY(strokes().empty());
        QVERIFY(!control<QPushButton>("strokes.clear")->isEnabled());
        scene().select({});
        QVERIFY(brush.hiddenAttribute().empty());

        // El rayo del centro de la vista va hacia donde mira la cámara.
        Viewport& view = window->viewport();
        const Ray ray = view.rayAt(QPointF(view.width() / 2.0, view.height() / 2.0));
        QVERIFY((ray.origin + ray.direction * view.camera().distance - view.camera().target).norm() < 1e-2f * view.camera().distance);
    }
    void losPuntosDelRecorteSeArrastranSobreLaImagen() {
        NodeId roto = 0;
        window->editor().edit("prueba", [&](Graph& g) {
            const NodeId color = g.addNode("image_color");
            g.setParam(color, "width", 200);
            g.setParam(color, "height", 100);
            roto = g.addNode("image_roto");
            g.connect(color, roto, 0);
            g.setDisplayNode(roto);
        });
        QVERIFY(settled());
        PictureView& view = window->pictureView();
        QTRY_VERIFY(view.isVisible());
        QVERIFY(view.handles().points.empty());  // solo con el nodo seleccionado
        scene().select({roto});
        QCOMPARE(view.handles().points.size(), size_t(4));
        QVERIFY(view.handles().outline.size() > 4);

        const auto points = [&] { return Roto::parse(std::get<std::string>(graph().find(roto)->params.at("shape"))).keys(); };
        const auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(&view, Qt::LeftButton, {}, view.toView(from).toPoint());
            for (int i = 1; i <= 4; ++i) {
                const QPointF at = view.toView(from + (to - from) * i / 4.0);
                QMouseEvent move(QEvent::MouseMove, at, view.mapToGlobal(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(&view, &move);
            }
            QTest::mouseRelease(&view, Qt::LeftButton, {}, view.toView(to).toPoint());
        };
        drag({-0.25, 0.25}, {-0.4, 0.4});
        QVERIFY((points()[0].points[0] - Vec2(-0.4f, 0.4f)).norm() < 0.02f);
        window->editor().undo();  // todo el arrastre se deshace de una vez
        QCOMPARE(points()[0].points[0], Vec2(-0.25f, 0.25f));
        QCOMPARE(view.handles().points[0], QPointF(-0.25, 0.25));

        // Doble clic: añade un punto fuera de los que hay y quita el que toca.
        QTest::mouseDClick(&view, Qt::LeftButton, {}, view.toView({0, 0.4}).toPoint());
        QCOMPARE(points()[0].points.size(), size_t(5));
        QTest::mouseDClick(&view, Qt::LeftButton, {}, view.toView(view.handles().points[1]).toPoint());
        QCOMPARE(points()[0].points.size(), size_t(4));

        // Animado, mover un punto guarda la forma en el fotograma que se ve.
        window->editor().edit("animar", [&](Graph& g) { g.setParam(roto, "animate", true); });
        window->timeline().setFrame(21);
        drag({0.25, -0.25}, {0.4, -0.4});
        QCOMPARE(points().size(), size_t(2));
        QCOMPARE(points()[1].frame, 21);
        window->timeline().setFrame(11);
        QVERIFY(std::abs(view.handles().points[2].x() - 0.325) < 0.02);
        window->timeline().setFrame(1);
        QVERIFY(settled());
    }
    void elPuntoQueSeSigueSeArrastraEnElPrimerFotograma() {
        NodeId track = 0;
        window->editor().edit("prueba", [&](Graph& g) {
            const NodeId words = g.addNode("image_text");
            track = g.addNode("image_track");
            g.connect(words, track, 0);
            g.setDisplayNode(track);
        });
        QVERIFY(settled());
        PictureView& view = window->pictureView();
        QTRY_VERIFY(view.isVisible());
        scene().select({track});
        QCOMPARE(view.handles().points.size(), size_t(1));
        Q_EMIT view.handleMoved(0, {0.1, 0.9});
        QCOMPARE(std::get<Vec3>(graph().find(track)->params.at("point")), Vec3(0.1f, 0.5f, 0));  // sin salirse
        window->timeline().setFrame(2);
        QVERIFY(view.handles().points.empty());
        window->timeline().setFrame(1);
        QVERIFY(settled());
    }
    void losEjemplosEncuentranSusTexturas() {
        QAction* example = nullptr;
        for (QAction* a : window->findChildren<QAction*>())
            if (a->text() == "Ladrillos") example = a;
        QVERIFY(example);
        example->trigger();
        QVERIFY(graph().findByName("ladrillo"));
        const QString path = QString::fromStdString(std::get<std::string>(graph().findByName("ladrillo")->params.at("texture")));
        QVERIFY2(QFileInfo(path).isAbsolute() && QFileInfo::exists(path), qPrintable(path));
        QVERIFY(settled());
    }
    void delGuionSaleLaPelicula() {
        clear();
        StudioPanel& studio = window->studio();
        QSignalSpy ended(&studio, &StudioPanel::ended);
        studio.findChild<QPlainTextEdit*>("script")->setPlainText("PERSONAJES\nAna: mujer\n\nINT. COCINA - DÍA\n\nAna entra.\n\nANA\nHola.\n");
        QTest::mouseClick(studio.findChild<QPushButton*>("film"), Qt::LeftButton);
        QVERIFY(studio.busy());
        QVERIFY(ended.wait(20000));
        QVERIFY2(graph().findByName("Ana"), qPrintable(studio.message()));
        auto* shots = studio.findChild<QListWidget*>("shots");
        QVERIFY(shots->count() > 1);
        shots->setCurrentRow(1);
        QVERIFY(window->timeline().frame() > 1);
        QVERIFY(settled());
        // Se ve por la cámara de la película hasta que se encuadra a mano.
        QVERIFY(window->viewport().throughScene());
        for (QAction* a : window->findChildren<QAction*>())
            if (a->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_F)) a->trigger();
        QVERIFY(!window->viewport().throughScene());
        // Al abrirla guardada, también se ve por su cámara.
        QTemporaryDir dir;
        const std::filesystem::path file = fromUtf8(dir.filePath("película.ffp").toStdString());
        QVERIFY(window->saveFile(file));
        QVERIFY(window->openFile(file));
        QVERIFY(settled());
        QVERIFY(window->viewport().throughScene());
    }
    void laPeliculaSeGuarda() {
        clear();
        window->editor().edit("caja", [](Graph& g) {
            g.addNode("box");
            Timeline t;
            t.last = 2;
            g.setTimeline(t);
        });
        QVERIFY(settled());
        QTemporaryDir dir;
        StudioPanel& studio = window->studio();
        QSignalSpy ended(&studio, &StudioPanel::ended);
        studio.findChild<QComboBox*>("filmQuality")->setCurrentIndex(0);
        studio.findChild<QComboBox*>("filmSize")->setCurrentIndex(0);
        const QString file = dir.filePath("película.avi");
        studio.saveFilm(file);
        QVERIFY(ended.wait(60000));
        QVERIFY2(QFileInfo(file).size() > 1000, qPrintable(studio.message()));
    }
    void seCreaConUnaFrase() {
        clear();
        StudioPanel& studio = window->studio();
        QSignalSpy ended(&studio, &StudioPanel::ended);
        auto* request = studio.findChild<QPlainTextEdit*>("request");
        request->setPlainText("una taza roja y una silla");
        QTest::mouseClick(studio.findChild<QPushButton*>("create"), Qt::LeftButton);
        QVERIFY(ended.wait(20000));
        const size_t made = graph().nodes().size();
        QVERIFY2(made >= 2, qPrintable(studio.message()));
        window->editor().undo();
        QCOMPARE(graph().nodes().size(), size_t(0));

        // Si se toca la escena mientras tanto, no se pisa.
        QTest::mouseClick(studio.findChild<QPushButton*>("create"), Qt::LeftButton);
        window->editor().edit("nodo", [](Graph& g) { g.addNode("box"); });
        QVERIFY(ended.wait(20000));
        QCOMPARE(graph().nodes().size(), size_t(1));
        QVERIFY(settled());
    }
    void unPersonajeSeTraeYArde() {
        clear();
        QTemporaryDir dir;
        const QString file = dir.path() + "/muñeco.glb";
        {
            Graph g;
            const NodeId id = g.addNode("box");
            g.setParam(id, "size", Vec3(0.5f, 1.8f, 0.4f));
            saveMesh(*Cooker().cook(g, id).geometry, fromUtf8(file.toStdString()));
        }
        StudioPanel& studio = window->studio();
        QSignalSpy ended(&studio, &StudioPanel::ended);
        studio.bringFile(file);
        QVERIFY(ended.wait(20000));
        QVERIFY2(graph().findByName("muñeco"), qPrintable(studio.message()));
        const size_t before = graph().nodes().size();
        studio.findChild<QLineEdit*>("effectText")->setText("que eche humo");
        QTest::mouseClick(studio.findChild<QPushButton*>("addEffect"), Qt::LeftButton);
        QVERIFY(ended.wait(20000));
        QVERIFY2(graph().findByName("Humo"), qPrintable(studio.message()));
        QVERIFY(settled());
        window->editor().undo();
        QCOMPARE(graph().nodes().size(), before);
        studio.findChild<QLineEdit*>("effectText")->setText("que cante");
        QTest::mouseClick(studio.findChild<QPushButton*>("addEffect"), Qt::LeftButton);
        QVERIFY(ended.wait(20000));
        QCOMPARE(graph().nodes().size(), before);
        QVERIFY(!studio.message().isEmpty());
        QVERIFY(settled());
    }
    void unSonidoSeDescribeYSeAnade() {
        clear();
        StudioPanel& studio = window->studio();
        auto* words = studio.findChild<QLineEdit*>("soundText");
        words->setText("explosión lejos");
        Q_EMIT words->editingFinished();
        QCOMPARE(studio.findChild<QComboBox*>("kind")->currentData().toString(), QString("explosion"));
        QVERIFY(studio.findChild<QSlider*>("distance")->value() > 30);
        studio.findChild<QPushButton*>("addSound")->click();
        const bool added = std::any_of(graph().nodes().begin(), graph().nodes().end(), [](const auto& n) { return n.second.type == "foley"; });
        QVERIFY(added);
        QVERIFY(settled());
    }
    void exportarEscribeElArchivo() {
        QTemporaryDir dir;
        const auto file = fromUtf8((dir.path() + "/salida.obj").toStdString());
        QSignalSpy spy(&window->cooking(), &CookController::exported);
        window->cooking().exportMesh(graph(), graph().displayNode(), {}, file);
        QVERIFY(spy.wait(10000));
        QVERIFY2(spy[0][1].toString().isEmpty(), qPrintable(spy[0][1].toString()));
        QVERIFY(std::filesystem::file_size(file) > 1000);
        bool asked = false;
        answer(QMessageBox::Ok, &asked, 1000);
        window->cooking().exportMesh(graph(), graph().displayNode(), {}, dir.path().toStdString() + "/no/a.obj");
        QVERIFY(spy.wait(10000));
        QVERIFY(!spy[1][1].toString().isEmpty());
        QVERIFY(asked);
    }
};

QTEST_MAIN(AppTest)
#include "test_app.moc"
