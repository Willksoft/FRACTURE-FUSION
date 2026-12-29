#pragma once

#include "ff/graph.h"

namespace ff::create {

/// Dónde está la escena en 3D: por encima de los sonidos, la película, la cámara y la composición.
struct Place {
    NodeId shown = kNoNode;  ///< Lo último que es geometría.
    NodeId below = kNoNode;  ///< A lo que está conectado, si hay algo detrás.
    size_t slot = 0;
    NodeId top = kNoNode;    ///< La escena entera, con su cámara.
    bool seen = true;        ///< Lo último es lo que se ve, o no se ve nada.
};
Place scenePlace(const Graph& graph);

/// Une objetos nuevos a la escena, que se buscó antes de añadirlos. Añade a `made` el nodo «Unir», si hace falta uno.
void joinScene(Graph& graph, const Place& place, const std::vector<NodeId>& solid, float x, std::vector<NodeId>& made);

/// Todo lo que salía de `before` sale ahora de `after`, menos lo que ya usan los nodos de `keep`.
void insertAfter(Graph& graph, NodeId before, NodeId after, const std::vector<NodeId>& keep);

}  // namespace ff::create
