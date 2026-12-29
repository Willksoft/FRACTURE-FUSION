#pragma once

#include "ff/cooker.h"
#include "ff/render/render_mesh.h"

#include <QElapsedTimer>
#include <QObject>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

namespace ff {

struct CookOutput {
    NodeId node = kNoNode;
    CookResult result;
    std::shared_ptr<const RenderMesh> mesh;  ///< nullptr si hubo un error.
};

/// Calcula en otro hilo para que la ventana siga respondiendo.
class CookController : public QObject {
    Q_OBJECT
public:
    /// Un cálculo que ya no hace falta se deja terminar si es corto: así, al
    /// arrastrar un control, se ven resultados intermedios.
    static constexpr int kPatienceMs = 400;

    explicit CookController(QObject* parent = nullptr);
    ~CookController() override;

    /// Pide calcular un nodo. Si llegan varias peticiones, solo cuenta la última.
    /// `mask`: atributo que se enseña con colores en lugar del material.
    /// No hace nada si el cambio no afecta al resultado, salvo con `force`.
    void request(const Graph& graph, NodeId node, const std::filesystem::path& baseDir, ColorMode color,
                 int frame = 1, bool force = false, const std::string& mask = {});
    /// Calcula un nodo y lo guarda, como malla o como imagen. No se cancela con otras peticiones.
    /// Con varios fotogramas, guarda un archivo numerado por cada uno.
    void exportMesh(const Graph& graph, NodeId node, const std::filesystem::path& baseDir,
                   const std::filesystem::path& file, int first = 1, int last = 0);

    bool busy() const { return pending_ > 0; }
    bool exporting() const { return exporting_ > 0; }

Q_SIGNALS:
    void started();
    void finished(const ff::CookOutput& output);
    void simulated(int frame);  ///< Avance de una simulación larga.
    void exported(const QString& file, const QString& error);

private:
    struct Job {
        Graph graph;
        NodeId node = kNoNode;
        std::filesystem::path baseDir;
        ColorMode color = ColorMode::Material;
        std::filesystem::path exportFile;  ///< Vacía si solo es para mostrar.
        int frame = 1, lastFrame = 1;
        std::string mask;
    };
    void run(std::stop_token quit);
    void work(const Job& job, std::stop_token stop);
    void stopIfStale();

    std::optional<Job> last_;  ///< Última petición de mostrar, para no repetirla.
    int pending_ = 0;          ///< Trabajos de mostrar sin resultado. Solo en el hilo de la ventana.

    int exporting_ = 0;        ///< Exportaciones sin terminar. Solo en el hilo de la ventana.

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<Job> next_;
    std::deque<Job> exports_;
    std::optional<std::stop_source> running_;  ///< Solo si se está calculando para mostrar.
    QElapsedTimer runningSince_;

    Cooker cooker_;  ///< Solo lo usa el hilo de cálculo.
    std::jthread thread_;
};

}  // namespace ff

Q_DECLARE_METATYPE(ff::CookOutput)
