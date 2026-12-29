#include "render_window.h"

#include "dialogs.h"
#include "ff/cooker.h"
#include "ff/files.h"
#include "ff/sequence.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace ff {
namespace {

QSpinBox* number(int low, int high, int value, const char* name) {
    auto* box = new QSpinBox;
    box->setRange(low, high);
    box->setValue(value);
    box->setObjectName(name);
    return box;
}

}  // namespace

RenderWindow::RenderWindow(std::function<RenderSource()> source, QWidget* parent)
    : QWidget(parent, Qt::Window), source_(std::move(source)) {
    setWindowTitle(tr("Render final"));
    width_ = number(16, 8192, 960, "width");
    height_ = number(16, 8192, 540, "height");
    samples_ = number(1, 100000, 32, "samples");
    samples_->setToolTip(tr("Cuantas más, menos grano y más tiempo.\nEn un equipo modesto, 8 con «Limpiar con IA» ya dan una buena imagen."));
    denoise_ = new QCheckBox(tr("Limpiar con IA"));
    denoise_->setChecked(true);
    denoise_->setToolTip(tr("Quita el grano al terminar. Se calcula en este equipo, sin internet."));
    gpu_ = new QCheckBox(tr("Usar la tarjeta gráfica"));
    gpu_->setObjectName("gpu");
    gpu_->setChecked(true);
    gpu_->setToolTip(tr("Si no hay ninguna, o la escena no cabe en ella, se usa el procesador"));
    start_ = new QPushButton;
    start_->setObjectName("start");
    save_ = new QPushButton(tr("Guardar imagen…"));
    animation_ = new QPushButton(tr("Animación…"));
    connect(start_, &QPushButton::clicked, this, [this] { running_ ? stop() : start(); });
    connect(save_, &QPushButton::clicked, this, [this] { saveImage(); });
    connect(animation_, &QPushButton::clicked, this, [this] { askAnimation(); });

    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel(tr("Tamaño")));
    bar->addWidget(width_);
    bar->addWidget(new QLabel("×"));
    bar->addWidget(height_);
    bar->addSpacing(12);
    bar->addWidget(new QLabel(tr("Muestras")));
    bar->addWidget(samples_);
    bar->addSpacing(12);
    bar->addWidget(denoise_);
    bar->addSpacing(12);
    bar->addWidget(gpu_);
    bar->addStretch();
    bar->addWidget(start_);
    bar->addWidget(save_);
    bar->addWidget(animation_);
    picture_ = new QLabel;
    picture_->setAlignment(Qt::AlignCenter);
    picture_->setMinimumSize(320, 180);
    picture_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    status_ = new QLabel;
    progress_ = new QProgressBar;
    progress_->setTextVisible(false);
    progress_->setMaximumHeight(6);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addWidget(picture_, 1);
    layout->addWidget(progress_);
    layout->addWidget(status_);
    resize(1000, 680);
    refresh();
}

RenderWindow::~RenderWindow() { closing_.request_stop(); }  // después se detiene el hilo y se espera a que acabe

void RenderWindow::refresh() {
    start_->setText(running_ ? tr("Parar") : tr("Renderizar"));
    for (QWidget* w : {static_cast<QWidget*>(width_), static_cast<QWidget*>(height_), static_cast<QWidget*>(samples_),
                       static_cast<QWidget*>(denoise_), static_cast<QWidget*>(gpu_), static_cast<QWidget*>(animation_)})
        w->setEnabled(!running_);
    save_->setEnabled(!image_.isNull());
}

void RenderWindow::post(std::function<void()> fn) { QMetaObject::invokeMethod(this, std::move(fn), Qt::QueuedConnection); }

void RenderWindow::showImage(const Image& im) {
    image_ = QImage(im.rgba.data(), im.width, im.height, im.width * 4, QImage::Format_RGBA8888).copy();
    picture_->setPixmap(QPixmap::fromImage(image_.scaled(picture_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    save_->setEnabled(true);
}

void RenderWindow::finish(const QString& text, bool failed) {
    running_ = false;
    status_->setText(text);
    status_->setStyleSheet(failed ? "color: #ff6b5e;" : "");
    refresh();
    Q_EMIT ended();
}

void RenderWindow::launch(std::function<void(std::stop_token, std::stop_token)> work) {
    if (thread_.joinable()) thread_.join();  // ya ha terminado: solo se lanza si no hay otro en marcha
    closing_ = {};
    running_ = true;
    status_->setStyleSheet({});
    refresh();
    thread_ = std::jthread([this, work = std::move(work), closing = closing_.get_token()](std::stop_token stop) {
        QString error;
        try {
            work(stop, closing);
        } catch (const std::bad_alloc&) {
            error = tr("No hay memoria suficiente.");
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        if (!error.isEmpty()) post([this, error] { finish(error, true); });
    });
}

void RenderWindow::start() {
    if (running_) return;
    const RenderSource s = source_();
    if (!s.geometry) return finish(tr("Todavía no hay nada que renderizar: espera a que termine el cálculo o revisa los errores."), true);
    if (s.geometry->picture) {
        showImage(s.geometry->picture->image());
        return finish(tr("Esta imagen ya está calculada: su tamaño y su calidad se eligen en «Renderizar escena»."), false);
    }
    const int w = width_->value(), h = height_->value(), samples = samples_->value();
    const bool denoise = denoise_->isChecked();
    const RenderDevice device = gpu_->isChecked() ? RenderDevice::Auto : RenderDevice::Cpu;
    progress_->setRange(0, samples);
    progress_->setValue(0);
    status_->setText(tr("Preparando…"));
    launch([this, s, w, h, samples, denoise, device](std::stop_token stop, std::stop_token closing) {
        QElapsedTimer total, sinceShown;
        total.start();
        PathTracer tracer(s.geometry, s.camera, w, h, false, device);
        while (tracer.samples() < samples && tracer.addSample(stop)) {
            const int done = tracer.samples();
            post([this, done, samples] {
                progress_->setValue(done);
                status_->setText(tr("Muestra %1 de %2").arg(done).arg(samples));
            });
            if (done < samples && (!sinceShown.isValid() || sinceShown.elapsed() > 700)) {
                post([this, im = tracer.image(false)] { showImage(im); });
                sinceShown.start();
            }
        }
        const int done = tracer.samples();
        std::shared_ptr<const Image> last;
        if (done > 0) last = std::make_shared<Image>(tracer.image(denoise, closing));
        if (closing.stop_requested()) last.reset();
        post([this, last, done, samples, seconds = double(total.elapsed()) / 1000, where = QString::fromStdString(tracer.deviceName()), problem = QString::fromStdString(tracer.gpuProblem())] {
            if (last) showImage(*last);
            finish(done < samples ? tr("Parado en la muestra %1").arg(done) : tr("Terminado en %L1 s · %2").arg(seconds, 0, 'f', 1).arg(where), false);
            status_->setToolTip(problem);
        });
    });
}

void RenderWindow::startAnimation(const std::filesystem::path& file, int first, int last) {
    if (running_) return;
    const RenderSource s = source_();
    if (s.node == kNoNode) return finish(tr("No se está mostrando ningún nodo."), true);
    const int w = width_->value(), h = height_->value(), samples = samples_->value();
    const bool denoise = denoise_->isChecked();
    const RenderDevice device = gpu_->isChecked() ? RenderDevice::Auto : RenderDevice::Cpu;
    progress_->setRange(0, (last - first + 1) * samples);
    progress_->setValue(0);
    status_->setText(tr("Preparando…"));
    launch([this, s, file, first, last, w, h, samples, denoise, device](std::stop_token stop, std::stop_token) {
        Cooker cooker;
        SequenceWriter writer(file, first, last, s.graph.timeline().fps);
        for (int frame = first; frame <= last; ++frame) {
            const CookResult result = cooker.cook(s.graph, s.node, s.folder, stop, frame);
            if (!result.cancelled && !result.geometry) {
                for (const auto& [id, report] : result.reports)
                    if (report.state == NodeReport::State::Error) throw std::runtime_error(report.message);
                throw std::runtime_error("No se puede renderizar porque hay nodos con errores");
            }
            if (!result.cancelled && result.geometry->picture) {
                writer.add(*result.geometry, frame);
                post([this, im = result.geometry->picture->image(), done = (frame - first + 1) * samples, frame, last] {
                    showImage(im);
                    progress_->setValue(done);
                    status_->setText(tr("Fotograma %1 de %2").arg(frame).arg(last));
                });
            } else if (!result.cancelled) {
                PathTracer tracer(result.geometry, s.camera, w, h, false, device);
                while (tracer.samples() < samples && tracer.addSample(stop)) {
                    const int done = (frame - first) * samples + tracer.samples();
                    post([this, done, frame, last] {
                        progress_->setValue(done);
                        status_->setText(tr("Fotograma %1 de %2").arg(frame).arg(last));
                    });
                }
                if (!stop.stop_requested()) {
                    const Image im = tracer.image(denoise, stop);
                    if (!stop.stop_requested()) {
                        writer.add(im, frame);
                        post([this, im] { showImage(im); });
                    }
                }
            }
            if (stop.stop_requested()) {
                // Un vídeo a medias también sirve: se guarda hasta aquí.
                if (frame > first) writer.finish();
                post([this, saved = frame - first] { finish(tr("Parado. Fotogramas guardados: %1").arg(saved), false); });
                return;
            }
        }
        writer.finish();
        post([this, folder = QString::fromStdString(toUtf8(file.parent_path()))] {
            finish(tr("Animación guardada en %1").arg(folder), false);
        });
    });
}

void RenderWindow::stop() {
    thread_.request_stop();
    status_->setText(tr("Parando…"));
}

void RenderWindow::saveImage() {
    const QImage copy = image_;  // la que se está viendo, aunque cambie mientras se elige el archivo
    QString file = QFileDialog::getSaveFileName(this, tr("Guardar imagen"), {}, tr("Imágenes PNG (*.png)"));
    file = withSuffix(this, file, "png");
    if (file.isEmpty()) return;
    if (copy.save(file, "PNG")) status_->setText(tr("Guardada: %1").arg(file));
    else QMessageBox::warning(this, tr("Render final"), tr("No se ha podido escribir %1").arg(file));
}

void RenderWindow::askAnimation() {
    const int length = source_().graph.timeline().last;
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Renderizar animación"));
    auto *first = number(1, length, 1, "first"), *last = number(1, length, length, "last");
    auto* form = new QFormLayout(&dialog);
    form->addRow(tr("Desde el fotograma"), first);
    form->addRow(tr("Hasta el fotograma"), last);
    form->addRow(new QLabel(tr("Se guarda un vídeo AVI o MP4, o una imagen PNG numerada por fotograma.")));
    auto* buttons = new QDialogButtonBox;
    buttons->addButton(tr("Elegir archivo…"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("Cancelar"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(first, &QSpinBox::valueChanged, last, &QSpinBox::setMinimum);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    QString chosen;
    QString file = QFileDialog::getSaveFileName(this, tr("Guardar animación"), {}, tr("Vídeo AVI (*.avi);;Vídeo MP4, necesita ffmpeg (*.mp4);;Imágenes PNG numeradas (*.png)"), &chosen);
    file = withSuffix(this, file, suffixOf(chosen));
    if (!file.isEmpty()) startAnimation(fromUtf8(file.toStdString()), first->value(), last->value());
}

void RenderWindow::closeEvent(QCloseEvent* event) {
    closing_.request_stop();
    if (running_) stop();
    event->accept();
}

void RenderWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (!image_.isNull())
        picture_->setPixmap(QPixmap::fromImage(image_.scaled(picture_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
}

}  // namespace ff
