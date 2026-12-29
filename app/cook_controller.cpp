#include "cook_controller.h"

#include "ff/files.h"
#include "ff/mesh_io.h"
#include "ff/paint.h"
#include "ff/sequence.h"

#include <QTimer>

namespace ff {
namespace {

/// Cierto si dos grafos dan el mismo resultado en ese nodo. Mover o renombrar
/// nodos, o tocar los que no intervienen, no lo cambia.
bool sameResult(const Graph& a, const Graph& b, NodeId target) {
    if (a.dependsOnTime(target) && a.timeline().fps != b.timeline().fps) return false;
    if (a.scriptsAllowed() != b.scriptsAllowed()) return false;
    const auto needed = a.upstream(target);
    if (needed != b.upstream(target)) return false;
    return std::all_of(needed.begin(), needed.end(), [&](NodeId id) {
        const Node &x = *a.find(id), &y = *b.find(id);
        return x.type == y.type && x.params == y.params && x.inputs == y.inputs && x.keys == y.keys;
    });
}

}  // namespace

CookController::CookController(QObject* parent)
    : QObject(parent) {
    cooker_.onSimulated = [this](int frame) {
        QMetaObject::invokeMethod(this, [this, frame] { Q_EMIT simulated(frame); }, Qt::QueuedConnection);
    };
    thread_ = std::jthread([this](std::stop_token quit) { run(quit); });
}

CookController::~CookController() {
    thread_.request_stop();
    {
        const std::lock_guard lock(mutex_);
        if (running_) running_->request_stop();
    }
    thread_.join();
}

void CookController::request(const Graph& graph, NodeId node, const std::filesystem::path& baseDir, ColorMode color,
                             int frame, bool force, const std::string& mask) {
    if (!force && last_ && last_->node == node && last_->baseDir == baseDir && last_->color == color && last_->mask == mask &&
        (last_->frame == frame || !graph.dependsOnTime(node)) &&
        sameResult(last_->graph, graph, node))
        return;
    last_ = Job{graph, node, baseDir, color, {}, frame, frame, mask};
    {
        const std::lock_guard lock(mutex_);
        if (!next_) ++pending_;  // si había otra esperando, esta ocupa su lugar
        next_ = last_;
    }
    wake_.notify_all();
    Q_EMIT started();
    stopIfStale();
}

void CookController::exportMesh(const Graph& graph, NodeId node, const std::filesystem::path& baseDir,
                               const std::filesystem::path& file, int first, int last) {
    ++exporting_;
    {
        const std::lock_guard lock(mutex_);
        exports_.push_back(Job{graph, node, baseDir, ColorMode::Material, file, first, std::max(first, last), {}});
    }
    wake_.notify_all();
    Q_EMIT started();
}

void CookController::stopIfStale() {
    const std::lock_guard lock(mutex_);
    if (!running_ || !next_) return;
    const qint64 left = kPatienceMs - runningSince_.elapsed();
    if (left <= 0)
        running_->request_stop();
    else
        QTimer::singleShot(left, this, &CookController::stopIfStale);
}

void CookController::run(std::stop_token quit) {
    std::unique_lock lock(mutex_);
    while (wake_.wait(lock, quit, [this] { return next_ || !exports_.empty(); })) {
        if (quit.stop_requested()) return;
        const bool show = next_.has_value();  // lo que se está viendo tiene prioridad
        Job job = show ? std::move(*next_) : std::move(exports_.front());
        std::stop_source source;
        if (show) next_.reset();
        else exports_.pop_front();
        // Una exportación solo se interrumpe al cerrar el programa.
        const std::stop_callback onQuit(quit, [source]() mutable { source.request_stop(); });
        if (show) {
            running_ = source;
            runningSince_.start();
        }
        lock.unlock();
        work(job, source.get_token());
        lock.lock();
        running_.reset();
    }
}

void CookController::work(const Job& job, std::stop_token stop) {
    CookOutput out;
    out.node = job.node;
    QString error;
    try {
        std::optional<SequenceWriter> writer;
        if (!job.exportFile.empty()) writer.emplace(job.exportFile, job.frame, job.lastFrame, job.graph.timeline().fps);
        for (int frame = job.frame; job.node != kNoNode && frame <= job.lastFrame; ++frame) {
            out.result = cooker_.cook(job.graph, job.node, job.baseDir, stop, frame);
            if (out.result.cancelled || !out.result.geometry) break;
            if (writer) writer->add(*out.result.geometry, frame);
        }
        if (writer && out.result.geometry && !out.result.cancelled) writer->finish();
        if (job.exportFile.empty()) {
            if (out.result.geometry)  // una imagen da una malla vacía
                out.mesh = std::make_shared<RenderMesh>(
                    job.mask.empty() ? buildRenderMesh(*out.result.geometry, {.color = job.color})
                                     : buildRenderMesh(withMaskColors(*out.result.geometry, job.mask)));
        } else if (!out.result.geometry) {
            error = tr("No se puede exportar porque hay nodos con errores.");
            for (const auto& [id, report] : out.result.reports)
                if (report.state == NodeReport::State::Error) error = QString::fromStdString(report.message);
        }
    } catch (const std::bad_alloc&) {
        error = tr("No hay memoria suficiente.");
    } catch (const std::exception& e) {
        error = QString::fromUtf8(e.what());
    }
    if (!job.exportFile.empty()) {
        const QString file = QString::fromStdString(toUtf8(job.exportFile));
        QMetaObject::invokeMethod(this, [this, file, error] {
            --exporting_;
            Q_EMIT exported(file, error);
        }, Qt::QueuedConnection);
        return;
    }
    if (!error.isEmpty()) {
        NodeReport& report = out.result.reports[job.node];
        report.state = NodeReport::State::Error;
        report.message = error.toStdString();
        out.mesh.reset();
    }
    QMetaObject::invokeMethod(this, [this, out = std::move(out)] {
        --pending_;
        if (!out.result.cancelled) Q_EMIT finished(out);
    }, Qt::QueuedConnection);
}

}  // namespace ff
