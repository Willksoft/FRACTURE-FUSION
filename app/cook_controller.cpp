#include "cook_controller.h"

#include "ff/files.h"
#include "ff/obj_io.h"

#include <QTimer>

namespace ff {
namespace {

/// Cierto si dos grafos dan el mismo resultado en ese nodo. Mover o renombrar
/// nodos, o tocar los que no intervienen, no lo cambia.
bool sameResult(const Graph& a, const Graph& b, NodeId target) {
    const auto needed = a.upstream(target);
    if (needed != b.upstream(target)) return false;
    return std::all_of(needed.begin(), needed.end(), [&](NodeId id) {
        const Node &x = *a.find(id), &y = *b.find(id);
        return x.type == y.type && x.params == y.params && x.inputs == y.inputs;
    });
}

}  // namespace

CookController::CookController(QObject* parent)
    : QObject(parent), thread_([this](std::stop_token quit) { run(quit); }) {}

CookController::~CookController() {
    thread_.request_stop();
    {
        const std::lock_guard lock(mutex_);
        if (running_) running_->request_stop();
    }
    thread_.join();
}

void CookController::request(const Graph& graph, NodeId node, const std::filesystem::path& baseDir, ColorMode color,
                             bool force) {
    if (!force && last_ && last_->node == node && last_->baseDir == baseDir && last_->color == color &&
        sameResult(last_->graph, graph, node))
        return;
    last_ = Job{graph, node, baseDir, color, {}};
    {
        const std::lock_guard lock(mutex_);
        if (!next_) ++pending_;  // si había otra esperando, esta ocupa su lugar
        next_ = last_;
    }
    wake_.notify_all();
    Q_EMIT started();
    stopIfStale();
}

void CookController::exportObj(const Graph& graph, NodeId node, const std::filesystem::path& baseDir,
                               const std::filesystem::path& file) {
    ++exporting_;
    {
        const std::lock_guard lock(mutex_);
        exports_.push_back(Job{graph, node, baseDir, ColorMode::Material, file});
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
        if (job.node != kNoNode) out.result = cooker_.cook(job.graph, job.node, job.baseDir, stop);
        if (job.exportFile.empty()) {
            if (out.result.geometry)
                out.mesh = std::make_shared<RenderMesh>(buildRenderMesh(*out.result.geometry, {.color = job.color}));
        } else if (out.result.geometry) {
            saveObj(*out.result.geometry, job.exportFile);
        } else {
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
