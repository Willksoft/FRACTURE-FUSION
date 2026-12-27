#pragma once

#include "ff/node_type.h"

namespace ff {

using NodeId = int;
inline constexpr NodeId kNoNode = 0;

struct Node {
    NodeId id = kNoNode;
    std::string type;
    std::string name;
    float x = 0, y = 0;  ///< Posición en el editor.
    ParamMap params;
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
    void setPosition(NodeId id, float x, float y);
    /// Cambia el nombre; si ya existe, le añade un número.
    void setName(NodeId id, std::string_view name);

    NodeId displayNode() const { return display_; }
    void setDisplayNode(NodeId id);

    /// El nodo y todo aquello de lo que depende, en orden de cálculo.
    std::vector<NodeId> upstream(NodeId id) const;

    bool operator==(const Graph& o) const { return nodes_ == o.nodes_ && display_ == o.display_; }

private:
    Node& at(NodeId id);
    std::string uniqueName(std::string_view wanted, NodeId self) const;

    const Registry* registry_;
    std::map<NodeId, Node> nodes_;
    NodeId display_ = kNoNode;
    NodeId nextId_ = 1;
};

}  // namespace ff
