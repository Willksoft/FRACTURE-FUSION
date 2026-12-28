#pragma once

#include "ff/node_type.h"

namespace ff {

using NodeId = int;
inline constexpr NodeId kNoNode = 0;

/// Valor fijado en un fotograma.
struct Keyframe {
    int frame = 1;
    ParamValue value;
    bool operator==(const Keyframe&) const = default;
};

/// Duración y ritmo de la animación. El primer fotograma es siempre el 1.
struct Timeline {
    int last = 120;
    int fps = 24;
    bool operator==(const Timeline&) const = default;
};

struct Node {
    NodeId id = kNoNode;
    std::string type;
    std::string name;
    float x = 0, y = 0;  ///< Posición en el editor.
    ParamMap params;
    std::map<std::string, std::vector<Keyframe>, std::less<>> keys;  ///< Valores animados, por orden de fotograma.
    std::vector<NodeId> inputs;  ///< kNoNode si la entrada está libre.

    bool operator==(const Node&) const = default;
};

/// Red de nodos. Es un valor: copiarla da una instantánea independiente, que es
/// lo que usan deshacer y el cálculo en segundo plano.
class Graph {
public:
    explicit Graph(const Registry& registry = Registry::builtin()) : registry_(&registry) {}

    const Registry& registry() const { return *registry_; }
    const std::map<NodeId, Node>& nodes() const { return nodes_; }
    const Node* find(NodeId id) const;
    const Node* findByName(std::string_view name) const;
    const NodeType& typeOf(const Node& node) const;

    /// Lanza std::invalid_argument si el tipo no existe.
    NodeId addNode(std::string_view type, float x = 0, float y = 0);
    /// Recupera un nodo guardado. Valida tipo, identificador y valores.
    void restoreNode(Node node);
    void removeNode(NodeId id);
    /// Copia nodos junto con las conexiones que hay entre ellos.
    std::vector<NodeId> duplicate(const std::vector<NodeId>& ids, float dx, float dy);

    /// Cierto si la conexión existe, la entrada es válida y no forma un círculo.
    bool canConnect(NodeId from, NodeId to, size_t slot) const;
    bool connect(NodeId from, NodeId to, size_t slot);
    void disconnect(NodeId to, size_t slot);

    void setParam(NodeId id, std::string_view name, ParamValue value);
    /// Cierto si ese tipo de valor se puede animar con claves.
    static bool canAnimate(ParamType type);
    void setKey(NodeId id, std::string_view name, int frame, ParamValue value);
    /// Al quitar la última clave, el valor se queda como estaba en ella.
    void removeKey(NodeId id, std::string_view name, int frame);

    const Timeline& timeline() const { return timeline_; }
    void setTimeline(Timeline timeline);
    /// Cierto si el resultado del nodo puede cambiar de un fotograma a otro.
    bool dependsOnTime(NodeId id) const;

    /// Permiso para ejecutar el código que trae el proyecto. No se guarda: lo da
    /// quien lo abre, cada vez.
    bool scriptsAllowed() const { return scripts_; }
    void allowScripts(bool allowed) { scripts_ = allowed; }

    void setPosition(NodeId id, float x, float y);
    /// Cambia el nombre; si ya existe, le añade un número.
    void setName(NodeId id, std::string_view name);

    NodeId displayNode() const { return display_; }
    void setDisplayNode(NodeId id);

    /// El nodo y todo aquello de lo que depende, en orden de cálculo.
    std::vector<NodeId> upstream(NodeId id) const;

    bool operator==(const Graph& o) const { return nodes_ == o.nodes_ && display_ == o.display_ && timeline_ == o.timeline_ && scripts_ == o.scripts_; }

private:
    Node& at(NodeId id);
    std::string uniqueName(std::string_view wanted, NodeId self) const;

    const Registry* registry_;
    std::map<NodeId, Node> nodes_;
    NodeId display_ = kNoNode;
    Timeline timeline_;
    bool scripts_ = false;
    NodeId nextId_ = 1;
};

}  // namespace ff
