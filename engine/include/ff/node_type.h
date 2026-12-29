#pragma once

#include "ff/geometry.h"

#include <filesystem>
#include <functional>
#include <stdexcept>
#include <stop_token>

namespace ff {

using ParamValue = std::variant<bool, int, double, Vec3, std::string>;
using ParamMap = std::map<std::string, ParamValue, std::less<>>;

enum class ParamType { Bool, Int, Float, Vector, Choice, FileOpen, FileSave, Text };

/// Describe un valor editable de un nodo. La interfaz crea sus controles a
/// partir de esta descripción, así que un nodo nuevo no necesita código de ventana.
struct ParamSpec {
    std::string name;
    std::string label;
    ParamType type = ParamType::Float;
    ParamValue defaultValue = 0.0;

    // Recorrido cómodo del control deslizante; se puede escribir un valor mayor.
    double softMin = 0, softMax = 1;
    // Límites que nunca se superan.
    double hardMin = std::numeric_limits<double>::lowest();
    double hardMax = std::numeric_limits<double>::max();

    std::vector<std::pair<std::string, std::string>> choices;  ///< (identificador, texto)
    std::string help;
    bool inView = false; ///< Texto que se rellena dibujando en la vista. No se enseña.
    bool volume = false;  ///< En los archivos: es humo.
    bool image = false;  ///< En los archivos: es una imagen y no una malla.
    bool sound = false;  ///< En los archivos: es un sonido.

    static ParamSpec boolean(std::string name, std::string label, bool value);
    static ParamSpec integer(std::string name, std::string label, int value, int softMin, int softMax);
    static ParamSpec real(std::string name, std::string label, double value, double softMin, double softMax);
    static ParamSpec vector(std::string name, std::string label, Vec3 value, double softMin, double softMax);
    static ParamSpec choice(std::string name, std::string label,
                            std::vector<std::pair<std::string, std::string>> choices);
    /// Texto de varias líneas, como un programa.
    static ParamSpec text(std::string name, std::string label, std::string value);
    /// Lo que se dibuja con el ratón en la vista, escrito.
    static ParamSpec drawn(std::string name, std::string label);
    static ParamSpec file(std::string name, std::string label, ParamType openOrSave);
    static ParamSpec imageFile(std::string name, std::string label);
    static ParamSpec soundFile(std::string name, std::string label);

    ParamSpec&& limits(double min, double max) &&;
    ParamSpec&& tip(std::string text) &&;

    /// Devuelve el valor ajustado a los límites, o lanza std::invalid_argument
    /// si el tipo no corresponde o no es un número válido.
    ParamValue sanitize(ParamValue value) const;
};

struct InputSpec {
    std::string label;
    bool optional = false;
};

/// Problema que el usuario puede entender y corregir. Se muestra en el nodo.
struct CookError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// El cálculo se ha interrumpido porque ya no hace falta su resultado.
struct Cancelled {};

struct NodeType;

/// Momento de la animación que se está calculando.
struct FrameTime {
    int frame = 1;
    int fps = 24;
};

/// Lo que ve un nodo mientras calcula: sus valores y sus entradas, solo de lectura.
class CookContext {
public:
    CookContext(const ParamMap& params, std::vector<std::shared_ptr<const Geometry>> inputs,
                std::filesystem::path baseDir, std::stop_token stop, FrameTime time = {}, bool scripts = false)
        : params_(params), inputs_(std::move(inputs)), baseDir_(std::move(baseDir)), stop_(std::move(stop)), time_(time), scripts_(scripts) {}

    size_t inputCount() const { return inputs_.size(); }
    bool hasInput(size_t index) const { return index < inputs_.size() && inputs_[index]; }
    const Geometry& input(size_t index) const;

    bool getBool(std::string_view name) const { return get<bool>(name); }
    int getInt(std::string_view name) const { return get<int>(name); }
    double getFloat(std::string_view name) const { return get<double>(name); }
    Vec3 getVec3(std::string_view name) const { return get<Vec3>(name); }
    const std::string& getString(std::string_view name) const { return get<std::string>(name); }
    const ParamValue& getValue(std::string_view name) const {
        auto it = params_.find(name);
        if (it == params_.end()) throw std::logic_error("Parámetro desconocido: " + std::string(name));
        return it->second;
    }
    /// Cierto si el usuario permite ejecutar el código que trae el proyecto.
    bool scriptsAllowed() const { return scripts_; }
    /// Ruta de un archivo; las relativas parten de la carpeta del proyecto.
    std::filesystem::path getPath(std::string_view name) const;

    int frame() const { return time_.frame; }
    double frameSeconds() const { return 1.0 / time_.fps; }
    /// Segundos desde el primer fotograma.
    double seconds() const { return (time_.frame - 1) * frameSeconds(); }

    void warn(std::string text);
    const std::string& warnings() const { return warnings_; }

    std::stop_token stopToken() const { return stop_; }
    void checkCancelled() const {
        if (stop_.stop_requested()) throw Cancelled{};
    }

private:
    template <class T>
    const T& get(std::string_view name) const {
        return std::get<T>(getValue(name));
    }

    const ParamMap& params_;
    std::vector<std::shared_ptr<const Geometry>> inputs_;
    std::filesystem::path baseDir_;
    std::stop_token stop_;
    FrameTime time_;
    bool scripts_;
    std::string warnings_;
};

/// Resultado que depende del fotograma anterior, como una caída o un humo.
///
/// Se crea con las entradas del fotograma 1 y avanza de uno en uno. Guarda lo
/// necesario para volver a mostrar cualquier fotograma ya calculado.
class Simulation {
public:
    virtual ~Simulation() = default;
    /// Calcula el fotograma `c.frame()`, el siguiente al último calculado. Si
    /// lanza una excepción, la simulación se descarta y habrá que repetirla.
    virtual void step(CookContext& c) = 0;
    /// Geometría de un fotograma ya calculado, `c.frame()`.
    virtual Geometry result(CookContext& c) const = 0;
    virtual size_t byteSize() const = 0;
};

/// Tramo de una entrada que se ve durante unos fotogramas, como un plano de una película.
struct InputSpan {
    size_t input = 0;
    int start = 1;   ///< Primer fotograma en el que se ve.
    int length = 1;  ///< Cuántos dura.
    int first = 1;   ///< Fotograma de la entrada con el que empieza.
};

/// Algo que suena.
struct SoundCue {
    std::filesystem::path file{};
    double start = 0;    ///< Segundos desde el principio.
    double skip = 0;     ///< Segundos del archivo que se saltan.
    double seconds = 0;  ///< Cuánto suena; 0, hasta el final.
    double fadeIn = 0, fadeOut = 0;
    float volume = 1;
    bool loop = false;
    std::string who{}, text{};  ///< Si es una voz: quién habla y qué dice.
};

/// Definición de una clase de nodo.
struct NodeType {
    std::string id;           ///< Identificador estable; se guarda en los proyectos.
    std::string label;        ///< Nombre visible.
    std::string category;
    std::string description;
    std::vector<InputSpec> inputs;
    bool variadic = false;    ///< Admite cualquier número de entradas.
    std::vector<ParamSpec> params;
    std::function<Geometry(CookContext&)> cook = {};
    /// Para nodos que dependen de algo externo, como un archivo: si este valor
    /// cambia, el resultado guardado en caché deja de servir.
    std::function<uint64_t(const CookContext&)> externalKey = {};
    bool exportsFile = false;  ///< Escribe un archivo cuando el usuario lo pide.

    /// Cierto si, con estos valores, el resultado cambia con el tiempo por sí solo.
    std::function<bool(const ParamMap&)> usesTime = {};
    /// Para nodos que simulan. Sustituye a `cook`.
    std::function<std::unique_ptr<Simulation>(CookContext&)> simulate = {};

    /// Para nodos que solo usan algunas entradas en cada momento, o en otro fotograma.
    /// Si falta, se piden todas en el fotograma actual. Recibe cuántas entradas hay.
    std::function<std::vector<InputSpan>(const CookContext&, size_t)> spans = {};
    /// Para nodos que suenan. Los tiempos son los del propio nodo.
    std::function<std::vector<SoundCue>(const CookContext&)> sound = {};

    const ParamSpec* findParam(std::string_view name) const;
};

class Registry {
public:
    /// Los nodos incluidos en el programa y los de las extensiones.
    static const Registry& builtin();
    /// Añade un nodo a los incluidos. Solo al arrancar, antes de calcular nada.
    static void extend(NodeType type);

    void add(NodeType type);
    const NodeType* find(std::string_view id) const;
    const std::vector<std::unique_ptr<const NodeType>>& types() const { return types_; }

private:
    std::vector<std::unique_ptr<const NodeType>> types_;
};

}  // namespace ff
