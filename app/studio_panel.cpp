#include "studio_panel.h"

#include "dialogs.h"
#include "ff/files.h"
#include "ff/render/film_job.h"
#include "ff/voice.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include <array>
#include <cmath>

namespace ff {
namespace {

QString text(std::string_view utf8) { return QString::fromUtf8(utf8.data(), qsizetype(utf8.size())); }
std::string utf8(const QString& t) { return t.toStdString(); }

QString notebook() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/estudio.ini"; }

QLabel* hint(const QString& t) {
    auto* label = new QLabel(t);
    label->setWordWrap(true);
    label->setStyleSheet("color: #9a9faa;");
    return label;
}
QSlider* slider(int value, const char* name) {
    auto* s = new QSlider(Qt::Horizontal);
    s->setRange(0, 100);
    s->setValue(value);
    s->setObjectName(name);
    return s;
}
template <class... Widgets>
QHBoxLayout* row(Widgets*... widgets) {
    auto* layout = new QHBoxLayout;
    (layout->addWidget(widgets), ...);
    return layout;
}
QScrollArea* scrolled(QWidget* page) {
    auto* area = new QScrollArea;
    area->setWidget(page);
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    return area;
}

}  // namespace

StudioPanel::StudioPanel(Editor& editor, QWidget* parent) : QWidget(parent), editor_(editor) {
    pages_ = new QTabWidget;
    pages_->setDocumentMode(true);  // la barra ocupa todo el ancho
    pages_->tabBar()->setDrawBase(false);
    pages_->setDocumentMode(true);
    pages_->addTab(scriptPage(), tr("Guion"));
    pages_->addTab(createPage(), tr("Crear"));
    pages_->addTab(effectsPage(), tr("Efectos"));
    pages_->addTab(scrolled(soundPage()), tr("Sonido"));
    pages_->addTab(scrolled(setupPage()), tr("IA y voces"));
    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setObjectName("studioStatus");
    progress_ = new QProgressBar;
    progress_->setTextVisible(false);
    progress_->setMaximumHeight(6);
    stop_ = new QPushButton(tr("Parar"));
    connect(stop_, &QPushButton::clicked, this, [this] {
        thread_.request_stop();
        status_->setText(tr("Parando…"));
    });
    auto* foot = new QHBoxLayout;
    foot->addWidget(status_, 1);
    foot->addWidget(stop_);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(pages_, 1);
    layout->addWidget(progress_);
    auto* footer = new QWidget;
    footer->setLayout(foot);
    foot->setContentsMargins(10, 4, 10, 8);
    layout->addWidget(footer);
    refresh();
}

StudioPanel::~StudioPanel() = default;  // el hilo es lo último que se declara: se para y se espera antes de cerrar lo demás

QWidget* StudioPanel::scriptPage() {
    // El guion se recuerda de una vez para otra: la película se puede volver a hacer con él.
    script_ = new QPlainTextEdit(QSettings(notebook(), QSettings::IniFormat).value("guion", text(screenplay::sample())).toString());
    connect(script_, &QPlainTextEdit::textChanged, this, [this] { QSettings(notebook(), QSettings::IniFormat).setValue("guion", script_->toPlainText()); });
    script_->setObjectName("script");
    script_->setPlaceholderText(tr("Escribe aquí el guion, o cuenta tu idea y pulsa «Escribir con IA»."));
    auto* film = new QPushButton(tr("Hacer la película"));
    film->setObjectName("film");
    film->setDefault(true);
    film->setStyleSheet("background: #ff8a3d; color: #17181b; font-weight: 600;");
    auto* write = new QPushButton(tr("Escribir con IA…"));
    write->setObjectName("writeWithAi");
    write->setToolTip(tr("Cuenta una idea y la IA escribe el guion, o pide cambios en el que hay"));
    connect(film, &QPushButton::clicked, this, [this] { makeFilm(); });
    connect(write, &QPushButton::clicked, this, [this] { writeWithAi(); });
    shots_ = new QListWidget;
    shots_->setObjectName("shots");
    shots_->setMaximumHeight(170);
    connect(shots_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item) Q_EMIT frameWanted(item->data(Qt::UserRole).toInt());
    });
    quality_ = new QComboBox;
    quality_->setObjectName("filmQuality");
    quality_->addItem(tr("Borrador"), int(FilmQuality::Draft));
    quality_->addItem(tr("Normal"), int(FilmQuality::Normal));
    quality_->addItem(tr("Cine (más lento)"), int(FilmQuality::Cinema));
    quality_->setCurrentIndex(1);
    frameSize_ = new QComboBox;
    frameSize_->setObjectName("filmSize");
    for (const QSize& s : {QSize(640, 360), QSize(1280, 720), QSize(1920, 1080), QSize(1920, 804)}) frameSize_->addItem(tr("%1 × %2").arg(s.width()).arg(s.height()), s);
    frameSize_->setCurrentIndex(1);
    captions_ = new QCheckBox(tr("Subtítulos"));
    captions_->setObjectName("filmCaptions");
    captions_->setToolTip(tr("Guarda también lo que se dice en un archivo .srt"));
    auto* keep = new QPushButton(tr("Guardar la película…"));
    keep->setObjectName("saveFilm");
    keep->setToolTip(tr("Hace el vídeo con luz realista y su sonido. Se puede parar y seguir otro día"));
    connect(keep, &QPushButton::clicked, this, [this] { askFilm(); });
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(hint(tr("Un guion normal: escena, acciones y diálogo. Sale la película entera, con decorados, personas, voces, cámaras y cortes. Después se puede tocar todo.")));
    layout->addWidget(script_, 1);
    layout->addLayout(row(write, film));
    layout->addWidget(new QLabel(tr("Planos")));
    layout->addWidget(shots_);
    layout->addLayout(row(quality_, frameSize_, captions_));
    layout->addWidget(keep);
    actions_.insert(actions_.end(), {film, write, keep});
    return page;
}

QWidget* StudioPanel::createPage() {
    request_ = new QPlainTextEdit;
    request_->setObjectName("request");
    request_->setPlaceholderText(tr("Una mujer mayor con abrigo rojo que diga «Buenas noches», una mesa de madera y una taza azul"));
    request_->setMaximumHeight(110);
    auto* create = new QPushButton(tr("Crear"));
    create->setObjectName("create");
    auto* change = new QPushButton(tr("Cambiar la escena con IA"));
    change->setObjectName("change");
    change->setToolTip(tr("«Que sea de noche», «acerca la cámara a Ana», «haz la mesa más grande»"));
    connect(create, &QPushButton::clicked, this, [this] { createThings(); });
    connect(change, &QPushButton::clicked, this, [this] { changeWithAi(); });
    auto* photo = new QPushButton(tr("Hacer un objeto con sus fotos…"));
    photo->setObjectName("photo");
    photo->setToolTip(tr("Con una foto de frente basta; con otra de lado sale mucho más parecido"));
    connect(photo, &QPushButton::clicked, this, [this] { askPhotos(); });
    auto* known = new QListWidget;
    for (const std::string& name : create::objects()) known->addItem(text(name));
    connect(known, &QListWidget::itemDoubleClicked, this, [this](const QListWidgetItem* item) {
        const QString now = request_->toPlainText().trimmed();
        request_->setPlainText(now.isEmpty() ? item->text() : now + ", " + item->text());
    });
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(hint(tr("Describe personas, objetos y sonidos, y aparecen en la escena al momento. Lo que no está en la lista lo modela la IA.")));
    layout->addWidget(request_);
    layout->addLayout(row(create, change));
    layout->addWidget(photo);
    layout->addWidget(new QLabel(tr("Se crean al momento, sin IA (doble clic para añadirlo a la frase)")));
    layout->addWidget(known, 1);
    actions_.insert(actions_.end(), {create, change, photo});
    return page;
}

QWidget* StudioPanel::effectsPage() {
    auto* bring = new QPushButton(tr("Traer personaje, modelo o toma…"));
    bring->setObjectName("bring");
    connect(bring, &QPushButton::clicked, this, [this] {
        if (const QString file = askFile(tr("Traer a la escena"), false); !file.isEmpty()) bringFile(file);
    });
    auto* list = new QListWidget;
    for (const std::string& name : create::effects()) list->addItem(text(name));
    effect_ = new QLineEdit;
    effect_->setObjectName("effectText");
    effect_->setPlaceholderText(tr("que arda, aura de energía verde, que se desintegre…"));
    auto* put = new QPushButton(tr("Poner el efecto"));
    put->setObjectName("addEffect");
    put->setToolTip(tr("Se le pone al nodo elegido en la red, a lo que nombre la frase o a lo último que se trajo. Empieza en el fotograma en que estás."));
    connect(list, &QListWidget::currentTextChanged, effect_, &QLineEdit::setText);
    connect(list, &QListWidget::itemDoubleClicked, this, [this] { addEffect(); });
    connect(effect_, &QLineEdit::returnPressed, this, [this] { addEffect(); });
    connect(put, &QPushButton::clicked, this, [this] { addEffect(); });
    auto* take = new QPushButton(tr("Toma con croma sobre la escena…"));
    take->setObjectName("chroma");
    connect(take, &QPushButton::clicked, this, [this] {
        if (const QString file = askFile(tr("Toma grabada con fondo verde o azul"), true); !file.isEmpty()) composeTake(file, {});
    });
    auto* over = new QPushButton(tr("…sobre otra imagen"));
    connect(over, &QPushButton::clicked, this, [this] {
        const QString file = askFile(tr("Toma grabada con fondo verde o azul"), true);
        const QString back = file.isEmpty() ? QString() : askFile(tr("Fondo"), true);
        if (!back.isEmpty()) composeTake(file, back);
    });
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(hint(tr("Trae un personaje o una toma y dile qué le pasa. Todo queda en la red de nodos, para afinarlo a mano.")));
    layout->addWidget(bring);
    layout->addWidget(list, 1);
    layout->addWidget(effect_);
    layout->addWidget(put);
    layout->addSpacing(8);
    layout->addWidget(new QLabel(tr("Croma: el color del fondo se detecta solo")));
    layout->addLayout(row(take, over));
    actions_.insert(actions_.end(), {bring, put, take, over});
    return page;
}

QWidget* StudioPanel::soundPage() {
    soundText_ = new QLineEdit;
    soundText_->setObjectName("soundText");
    soundText_->setPlaceholderText(tr("explosión enorme lejos, puerta de metal, música triste…"));
    connect(soundText_, &QLineEdit::editingFinished, this, [this] { describeSound(); });
    kind_ = new QComboBox;
    kind_->setObjectName("kind");
    for (const auto& k : foley::kinds()) kind_->addItem(text(k.label), text(k.id));
    material_ = new QComboBox;
    for (const auto& [id, label] : foley::materials()) material_->addItem(text(label), text(id));
    intensity_ = slider(60, "intensity"), size_ = slider(50, "size"), distance_ = slider(0, "distance"), room_ = slider(20, "room");
    seconds_ = new QSpinBox;
    seconds_->setRange(0, 600);
    seconds_->setSuffix(tr(" s"));
    seconds_->setSpecialValueText(tr("La que pida el efecto"));
    seed_ = new QSpinBox;
    seed_->setObjectName("seed");
    seed_->setRange(1, 1'000'000);
    seed_->setToolTip(tr("Con cada número sale una variación distinta del mismo sonido"));
    variations_ = new QSpinBox;
    variations_->setRange(1, 500);
    variations_->setValue(1);
    auto* form = new QFormLayout;
    form->addRow(tr("Descripción"), soundText_);
    form->addRow(tr("Efecto"), kind_);
    form->addRow(tr("Material"), material_);
    form->addRow(tr("Duración"), seconds_);
    form->addRow(tr("Intensidad"), intensity_);
    form->addRow(tr("Tamaño"), size_);
    form->addRow(tr("Distancia"), distance_);
    form->addRow(tr("Reverberación"), room_);
    form->addRow(tr("Variación"), seed_);
    auto* play = new QPushButton(tr("Escuchar"));
    play->setObjectName("listen");
    auto* another = new QPushButton(tr("Otra variación"));
    auto* insert = new QPushButton(tr("Añadir a la escena"));
    insert->setObjectName("addSound");
    auto* save = new QPushButton(tr("Guardar WAV…"));
    connect(play, &QPushButton::clicked, this, [this] { listen(); });
    connect(another, &QPushButton::clicked, this, [this] {
        seed_->setValue(seed_->value() + 1);
        listen();
    });
    connect(insert, &QPushButton::clicked, this, [this] { addSound(); });
    connect(save, &QPushButton::clicked, this, [this] { saveSounds(); });
    auto* many = row(new QLabel(tr("Variaciones")), variations_, save);
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(hint(tr("Efectos de cine y música hechos desde cero, sin grabaciones: son tuyos. Se guardan a 48 kHz y 24 bits.")));
    layout->addLayout(form);
    layout->addLayout(row(play, another));
    layout->addWidget(insert);
    layout->addLayout(many);
    layout->addStretch();
    actions_.insert(actions_.end(), {play, another, insert, save});
    return page;
}

QWidget* StudioPanel::setupPage() {
    const assistant::Settings from = assistant::fromEnvironment();
    service_ = new QComboBox;
    service_->setObjectName("service");
    service_->addItem(tr("En este equipo: gratis y sin internet"));
    service_->addItem(tr("Ollama u otro servicio compatible"));
    service_->addItem(tr("Claude, con tu clave de Anthropic"));
    service_->setCurrentIndex(int(from.service));
    url_ = new QLineEdit(from.url.empty() ? "http://localhost:11434/v1" : text(from.url));
    model_ = new QLineEdit(text(from.model));
    model_->setPlaceholderText(tr("El de siempre"));
    key_ = new QLineEdit(text(from.key));
    key_->setEchoMode(QLineEdit::Password);
    key_->setToolTip(tr("Solo se recuerda mientras el programa está abierto. Nunca se guarda en el proyecto."));
    auto* form = new QFormLayout;
    form->addRow(tr("IA"), service_);
    form->addRow(tr("Dirección"), url_);
    form->addRow(tr("Modelo"), model_);
    form->addRow(tr("Clave"), key_);
    auto* note = hint({});
    const auto adapt = [this, form, note](int index) {
        const auto s = assistant::Service(index);
        form->setRowVisible(url_, s == assistant::Service::Compatible);
        form->setRowVisible(model_, s != assistant::Service::Local);
        form->setRowVisible(key_, s != assistant::Service::Local);
        note->setText(s == assistant::Service::Local ? tr("Nada sale de este equipo. Escribe más despacio que un servicio de internet.")
                      : s == assistant::Service::Compatible ? tr("Lo que pidas y la descripción de la escena se envían a esa dirección.")
                      : tr("Lo que pidas y la descripción de la escena se envían a Anthropic, que cobra a tu cuenta. El modelo de siempre exige que Anthropic guarde los datos 30 días. Si un modelo no contesta, puede contestar otro de Anthropic."));
    };
    connect(service_, &QComboBox::currentIndexChanged, this, adapt);
    adapt(service_->currentIndex());

    aiState_ = new QLabel, voiceState_ = new QLabel;
    installAi_ = new QPushButton(tr("Descargar…")), installVoices_ = new QPushButton(tr("Descargar…"));
    installAi_->setObjectName("installAi"), installVoices_->setObjectName("installVoices");
    connect(installAi_, &QPushButton::clicked, this, [this] { installAi(); });
    connect(installVoices_, &QPushButton::clicked, this, [this] { installVoices(); });
    auto* downloads = new QFormLayout;
    downloads->addRow(aiState_, installAi_);
    downloads->addRow(voiceState_, installVoices_);
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(hint(tr("La IA es opcional: el guion, las personas, los objetos y los sonidos conocidos funcionan sin ella.")));
    layout->addLayout(form);
    layout->addWidget(note);
    layout->addSpacing(12);
    layout->addWidget(new QLabel(tr("Se descargan una vez y luego funcionan sin internet")));
    layout->addLayout(downloads);
    layout->addStretch();
    return page;
}

// ---- Trabajo en otro hilo

void StudioPanel::post(std::function<void()> fn) { QMetaObject::invokeMethod(this, std::move(fn), Qt::QueuedConnection); }

void StudioPanel::progress(double part) {
    post([this, part] {
        progress_->setRange(0, 1000);
        progress_->setValue(int(std::clamp(part, 0.0, 1.0) * 1000));
    });
}

void StudioPanel::say(const QString& message, bool failed) {
    message_ = message;
    status_->setText(message);
    status_->setStyleSheet(failed ? "color: #ff6b5e;" : "");
}

void StudioPanel::refresh() {
    for (QPushButton* b : actions_) b->setEnabled(!busy_);
    progress_->setVisible(busy_);
    stop_->setVisible(busy_);
    const bool ai = assistant::installed(), voices = voiceInstalled();
    aiState_->setText(ai ? tr("IA del equipo: lista") : tr("IA del equipo (%L1 GB)").arg(double(assistant::installBytes()) / 1e9, 0, 'f', 1));
    voiceState_->setText(voices ? tr("Voces en español: listas") : tr("Voces en español"));
    installAi_->setVisible(!ai), installVoices_->setVisible(!voices);
    installAi_->setEnabled(!busy_), installVoices_->setEnabled(!busy_);
}

void StudioPanel::run(const QString& doing, Work work) {
    if (busy_) return;
    if (thread_.joinable()) thread_.join();  // ya ha terminado
    busy_ = true;
    say(doing);
    progress_->setRange(0, 0);
    refresh();
    thread_ = std::jthread([this, work = std::move(work)](std::stop_token stop) {
        std::function<void()> then;
        QString error;
        try {
            then = work(stop);
        } catch (const std::bad_alloc&) {
            error = tr("No hay memoria suficiente.");
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        post([this, then = std::move(then), error, stopped = stop.stop_requested()] {
            busy_ = false;
            refresh();
            if (stopped) say(tr("Parado."));
            else if (!error.isEmpty()) say(error, true);
            else if (then) then();
            Q_EMIT ended();
        });
    });
}

assistant::Settings StudioPanel::settings() const {
    assistant::Settings s;
    s.service = assistant::Service(service_->currentIndex());
    s.url = utf8(url_->text().trimmed()), s.model = utf8(model_->text().trimmed()), s.key = utf8(key_->text().trimmed());
    if (s.service == assistant::Service::Local) s.url.clear(), s.model.clear(), s.key.clear();
    return s;
}

void StudioPanel::replaceScene(const Graph& before, Graph after, const QString& label) {
    // El cálculo puede tardar minutos: no se pisa lo que se haya hecho mientras tanto.
    if (!(editor_.graph() == before)) return say(tr("La escena ha cambiado mientras tanto. Vuelve a pedirlo."), true);
    editor_.edit(label, [&](Graph& g) { g = std::move(after); });
    editor_.endStep();
    Q_EMIT sceneChanged();
}

// ---- Órdenes

void StudioPanel::makeFilm() {
    run(tr("Preparando la película…"), [this, source = utf8(script_->toPlainText())](std::stop_token) -> std::function<void()> {
        auto film = std::make_shared<screenplay::Film>(screenplay::direct(screenplay::read(source)));
        return [this, film] {
            {
                const QSignalBlocker quiet(shots_);
                shots_->clear();
                const int fps = film->graph.timeline().fps;
                for (const auto& s : film->shots) {
                    auto* item = new QListWidgetItem(tr("%L1 s — %2").arg(s.from, 0, 'f', 1).arg(text(s.name)), shots_);
                    // Un poco después del corte, cuando ya no hay fundido.
                    item->setData(Qt::UserRole, 1 + int(std::lround((s.from + std::min(0.4 * s.seconds, 1.0)) * fps)));
                }
            }
            Q_EMIT filmReady(film->graph);
            QString done = tr("Película de %1 segundos y %2 planos.").arg(int(std::lround(film->seconds))).arg(film->shots.size());
            for (const auto& note : film->notes) done += "\n" + text(note);
            if (!voiceInstalled()) done += "\n" + tr("Para que hablen, descarga las voces en «IA y voces».");
            say(done);
        };
    });
}

void StudioPanel::askFilm() {
    if (editor_.graph().displayNode() == kNoNode) return say(tr("Todavía no hay película: escribe el guion y pulsa «Hacer la película»."), true);
    QString file = QFileDialog::getSaveFileName(this, tr("Guardar la película"), {}, tr("Vídeo MP4 (*.mp4);;Vídeo AVI (*.avi)"));
    if (file.isEmpty()) return;
    if (QFileInfo(file).suffix().isEmpty()) file += ".mp4";
    saveFilm(file);
}

void StudioPanel::saveFilm(const QString& file) {
    FilmJobOptions options;
    const QSize size = frameSize_->currentData().toSize();
    options.image.width = size.width(), options.image.height = size.height();
    options.image.quality = FilmQuality(quality_->currentData().toInt());
    options.output = fromUtf8(utf8(file));
    options.subtitles = captions_->isChecked();
    run(tr("Haciendo la película…"), [this, file, options, graph = editor_.graph(), folder = editor_.folder()](std::stop_token stop) -> std::function<void()> {
        FilmJob job(graph, graph.displayNode(), folder, options);
        job.run([this](const FilmJob::Progress& p) {
            progress(double(p.done) / std::max(1, p.total));
            QString now = p.joining ? tr("Guardando el vídeo…") : tr("Fotograma %1 de %2").arg(p.done).arg(p.total);
            if (!p.joining && p.secondsLeft > 0) {
                const int minutes = int(std::ceil(p.secondsLeft / 60));
                now += minutes < 60 ? tr(", quedan unos %1 min").arg(minutes) : tr(", quedan unas %L1 h").arg(minutes / 60.0, 0, 'f', 1);
            }
            post([this, now] { say(now); });
        }, stop);
        return [this, file] { say(tr("Película guardada en %1").arg(file)); };
    });
}

void StudioPanel::writeWithAi() {
    const QString now = script_->toPlainText().trimmed();
    const bool fresh = now.isEmpty() || now == text(screenplay::sample()).trimmed();
    const auto idea = askText(this, tr("Escribir con IA"), fresh ? tr("¿De qué va la película?") : tr("¿Qué cambio en el guion? Para empezar otro, borra antes el que hay."));
    if (idea.isEmpty()) return;
    run(tr("La IA está escribiendo…"), [this, s = settings(), idea = utf8(idea), current = fresh ? std::string() : utf8(now)](std::stop_token stop) -> std::function<void()> {
        const std::string written = assistant::writeScript(s, idea, current, stop);
        return [this, written] {
            // Así se puede deshacer con Ctrl+Z.
            script_->selectAll();
            script_->insertPlainText(text(written));
            say(tr("Guion listo. Léelo, cambia lo que quieras y pulsa «Hacer la película»."));
        };
    });
}

void StudioPanel::createThings() {
    const std::string request = utf8(request_->toPlainText().trimmed());
    if (request.empty()) return say(tr("Escribe qué quieres crear."), true);
    const Graph before = editor_.graph();
    run(tr("Creando…"), [this, before, request, s = settings()](std::stop_token stop) -> std::function<void()> {
        auto after = std::make_shared<Graph>(before);
        auto made = create::add(*after, request);
        if (made.empty()) {
            if (s.service == assistant::Service::Local && !assistant::installed())
                throw std::runtime_error("Eso no está entre lo conocido. Con la IA, que se descarga en «IA y voces», se puede pedir cualquier cosa");
            post([this] { say(tr("La IA lo está modelando…")); });
            made.push_back(create::add(*after, assistant::model(s, request, {}, stop)));
        }
        QStringList names;
        for (const NodeId id : made) names << text(after->find(id)->name);
        return [this, before, after, names] {
            say(tr("Creado: %1").arg(names.join(", ")));
            replaceScene(before, std::move(*after), tr("Crear"));
        };
    });
}

QString StudioPanel::askFile(const QString& title, bool pictures, bool still) {
    const QString images = QString("*.png *.jpg *.jpeg *.exr *.hdr") + (still ? "" : " *.avi *.mp4 *.mov *.mkv *.webm");
    const QString all = pictures ? images : "*.glb *.gltf *.fbx *.usd *.usda *.usdc *.usdz *.obj *.stl *.ply *.abc *.vdb " + images;
    return QFileDialog::getOpenFileName(this, title, text(toUtf8(editor_.folder())), tr("Se pueden leer (%1)").arg(all));
}

void StudioPanel::bringFile(const QString& file) {
    const Graph before = editor_.graph();
    run(tr("Leyendo…"), [this, before, file = fromUtf8(utf8(file)), folder = editor_.folder()](std::stop_token) -> std::function<void()> {
        auto after = std::make_shared<Graph>(before);
        const NodeId made = create::bring(*after, file, folder);
        const QString name = text(after->find(made)->name);
        return [this, before, after, name] {
            say(tr("En la escena: %1").arg(name));
            replaceScene(before, std::move(*after), tr("Traer"));
        };
    });
}

void StudioPanel::askPhotos() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("De fotos a 3D"));
    dialog.setMinimumWidth(460);
    auto* form = new QFormLayout(&dialog);
    form->addRow(hint(tr("Un solo objeto, entero y sobre un fondo liso. Mejor desde lejos y con zum. La de lado, con el frente hacia la izquierda.")));
    auto* height = new QDoubleSpinBox;
    auto* hollow = new QCheckBox(tr("Vacío por dentro, como una taza o un jarrón"));
    auto* buttons = new QDialogButtonBox;
    auto* make = buttons->addButton(tr("Hacer en 3D"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("Cancelar"), QDialogButtonBox::RejectRole);
    make->setEnabled(false);
    std::array<QString, 4> files;
    const std::array<QString, 4> labels = {tr("Frente"), tr("Lado (opcional)"), tr("Atrás (opcional)"), tr("Desde arriba (opcional)")};
    for (size_t k = 0; k < files.size(); ++k) {
        auto* pick = new QPushButton(tr("Elegir…"));
        connect(pick, &QPushButton::clicked, &dialog, [this, pick, make, hollow, k, &files, &labels] {
            const QString file = askFile(labels[k], true, true);
            if (file.isEmpty()) return;
            files[k] = file;
            pick->setText(QFileInfo(file).fileName());
            pick->setIcon(QIcon(QPixmap(file).scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
            pick->setIconSize(QSize(48, 48));
            if (k == 0) make->setEnabled(true), hollow->setChecked(create::vessel(utf8(QFileInfo(file).completeBaseName())));
        });
        form->addRow(labels[k], pick);
    }
    height->setDecimals(3);
    height->setRange(0.005, 1000);
    height->setSingleStep(0.05);
    height->setValue(0.3);
    height->setSuffix(tr(" m"));
    form->addRow(tr("Alto real"), height);
    form->addRow(hollow);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || files[0].isEmpty()) return;
    const auto path = [&](size_t k) { return fromUtf8(utf8(files[k])); };
    modelPhotos({path(0), path(1), path(2), path(3), height->value(), hollow->isChecked()});
}

void StudioPanel::modelPhotos(const create::Photos& photos) {
    const Graph before = editor_.graph();
    run(tr("Midiendo las fotos…"), [this, before, photos, folder = editor_.folder()](std::stop_token) -> std::function<void()> {
        auto after = std::make_shared<Graph>(before);
        const QString name = text(after->find(create::photos(*after, photos, folder))->name);
        const bool one = photos.side.empty();
        return [this, before, after, name, one] {
            say(one ? tr("En la escena: %1. Con una foto de lado, que se añade en su nodo, se parecerá más.").arg(name) : tr("En la escena: %1.").arg(name));
            replaceScene(before, std::move(*after), tr("De imagen a 3D"));
        };
    });
}

void StudioPanel::addEffect() {
    const std::string request = utf8(effect_->text().trimmed());
    if (request.empty()) return say(tr("Elige un efecto o escríbelo."), true);
    const Graph before = editor_.graph();
    NodeId who = chosen();
    // Con la cámara, un sonido o una imagen elegidos, se busca a quién se refiere.
    if (const Node* n = before.find(who); n && (n->type == "scene" || n->type == "film" || n->type == "sound" || n->type == "foley" || (n->type.starts_with("image_") && n->type != "image_to_3d"))) who = kNoNode;
    if (who == kNoNode) who = create::subject(before, request);
    if (who == kNoNode) return say(tr("Trae antes un personaje, o crea algo en la escena."), true);
    run(tr("Preparando el efecto…"), [this, before, request, who, folder = editor_.folder(), start = frame()](std::stop_token) -> std::function<void()> {
        auto after = std::make_shared<Graph>(before);
        if (create::effect(*after, who, request, folder, start).empty())
            throw std::runtime_error("Ese efecto no está en la lista. En «Crear», con «Cambiar la escena con IA», se puede pedir con otras palabras");
        const QString name = text(before.find(who)->name);
        return [this, before, after, name, request] {
            say(tr("%1: %2. Dale a reproducir para verlo.").arg(name, text(request)));
            replaceScene(before, std::move(*after), tr("Efecto"));
        };
    });
}

void StudioPanel::composeTake(const QString& take, const QString& background) {
    const Graph before = editor_.graph();
    run(tr("Recortando la toma…"), [this, before, take = fromUtf8(utf8(take)), back = fromUtf8(utf8(background)), folder = editor_.folder()](std::stop_token) -> std::function<void()> {
        auto after = std::make_shared<Graph>(before);
        create::chroma(*after, take, back, folder);
        return [this, before, after] {
            say(tr("Toma compuesta. En el nodo «Croma» se afina el recorte."));
            replaceScene(before, std::move(*after), tr("Croma"));
        };
    });
}

void StudioPanel::changeWithAi() {
    const std::string request = utf8(request_->toPlainText().trimmed());
    if (request.empty()) return say(tr("Escribe qué quieres cambiar."), true);
    const Graph before = editor_.graph();
    run(tr("La IA está pensando los cambios…"), [this, before, request, s = settings(), folder = editor_.folder()](std::stop_token stop) -> std::function<void()> {
        auto after = std::make_shared<Graph>(before);
        QStringList done;
        for (const auto& line : assistant::edit(s, *after, request, stop, folder)) done << text(line);
        return [this, before, after, done] {
            say(done.join("\n"));
            replaceScene(before, std::move(*after), tr("Cambiar con IA"));
        };
    });
}

foley::Effect StudioPanel::effect() const {
    foley::Effect e;
    e.kind = utf8(kind_->currentData().toString()), e.material = utf8(material_->currentData().toString());
    e.seconds = seconds_->value(), e.seed = seed_->value();
    e.intensity = intensity_->value() / 100.0, e.size = size_->value() / 100.0, e.distance = distance_->value() / 100.0, e.room = room_->value() / 100.0;
    return e;
}

void StudioPanel::showEffect(const foley::Effect& e) {
    kind_->setCurrentIndex(std::max(0, kind_->findData(text(e.kind))));
    material_->setCurrentIndex(std::max(0, material_->findData(text(e.material))));
    seconds_->setValue(int(std::ceil(e.seconds)));
    intensity_->setValue(int(std::lround(e.intensity * 100))), size_->setValue(int(std::lround(e.size * 100)));
    distance_->setValue(int(std::lround(e.distance * 100))), room_->setValue(int(std::lround(e.room * 100)));
}

void StudioPanel::describeSound() {
    const QString wanted = soundText_->text().trimmed();
    if (wanted.isEmpty()) return;
    if (const auto e = foley::describe(utf8(wanted))) {
        showEffect(*e);
        say(tr("%1. Ajústalo y pulsa «Escuchar».").arg(kind_->currentText()));
    } else say(tr("No conozco ese sonido. Elige el más parecido en «Efecto» y ajústalo."), true);
}

void StudioPanel::listen() {
    player_.pause();
    run(tr("Haciendo el sonido…"), [this, e = effect()](std::stop_token stop) -> std::function<void()> {
        auto sound = std::make_shared<Sound>(foley::make(e, stop));
        return [this, sound] {
            const double seconds = sound->seconds();
            player_.load(std::move(*sound));
            player_.seek(0);
            player_.play();
            if (player_.problem().empty()) say(tr("Dura %L1 segundos.").arg(seconds, 0, 'f', 1));
            else say(text(player_.problem()), true);
        };
    });
}

void StudioPanel::saveSounds() {
    const int count = variations_->value();
    QString file = QFileDialog::getSaveFileName(this, tr("Guardar sonido"), {}, tr("Sonido WAV (*.wav)"));
    file = withSuffix(this, file, "wav");
    if (file.isEmpty()) return;
    run(tr("Guardando…"), [this, e = effect(), count, path = fromUtf8(utf8(file))](std::stop_token stop) mutable -> std::function<void()> {
        for (int i = 0; i < count && !stop.stop_requested(); ++i, ++e.seed) {
            auto one = path;
            if (count > 1) one.replace_filename(fromUtf8(toUtf8(path.stem()) + "-" + std::to_string(i + 1) + ".wav"));
            foley::saveWav24(foley::make(e, stop), one);
            progress(double(i + 1) / count);
        }
        return [this, count] { say(count > 1 ? tr("Guardados %1 sonidos.").arg(count) : tr("Guardado.")); };
    });
}

void StudioPanel::addSound() {
    const foley::Effect e = effect();
    create::Object o;
    o.name = utf8(kind_->currentText()), o.type = "foley";
    o.params = {{"kind", e.kind}, {"material", e.material}, {"seconds", e.seconds}, {"intensity", e.intensity}, {"size", e.size}, {"distance", e.distance}, {"room", e.room}, {"seed", e.seed}};
    editor_.edit(tr("Añadir un sonido"), [&](Graph& g) { create::add(g, o); });
    editor_.endStep();
    say(tr("Añadido a la escena: %1").arg(kind_->currentText()));
    Q_EMIT sceneChanged();
}

void StudioPanel::installAi() {
    const auto answer = QMessageBox::question(this, tr("Descargar la IA"),
        tr("Se descargan %L1 GB de huggingface.co y github.com: el modelo Qwen3-VL 4B (licencia Apache 2.0) y el programa llama.cpp (licencia MIT).\n\n"
           "Después funciona sin internet y sin cuenta. Para usarla hacen falta unos 5 GB de memoria libre.\n\n¿Descargarla ahora?").arg(double(assistant::installBytes()) / 1e9, 0, 'f', 1));
    if (answer != QMessageBox::Yes) return;
    run(tr("Descargando la IA…"), [this](std::stop_token stop) -> std::function<void()> {
        assistant::install([this](double part) { progress(part); }, stop);
        return [this] { say(tr("La IA del equipo está lista.")); };
    });
}

void StudioPanel::installVoices() {
    const auto answer = QMessageBox::question(this, tr("Descargar las voces"),
        tr("Se descargan las voces en español Kokoro (licencia Apache 2.0) y ONNX Runtime (licencia MIT) de huggingface.co y github.com.\n\n"
           "Después funcionan sin internet.\n\n¿Descargarlas ahora?"));
    if (answer != QMessageBox::Yes) return;
    run(tr("Descargando las voces…"), [this](std::stop_token stop) -> std::function<void()> {
        installVoice([this](double part) { progress(part); }, stop);
        return [this] { say(tr("Las voces están listas. Vuelve a pulsar «Hacer la película» para oírlas.")); };
    });
}

}  // namespace ff
