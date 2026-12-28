#pragma once

#include "ff/graph.h"

namespace ff {

/// Recuerda el código que se ha escrito o permitido en este equipo, para no
/// preguntar otra vez por él. Si cambia una sola letra, se vuelve a preguntar.
bool isTrusted(const Graph& graph);
void rememberTrust(const Graph& graph);

}  // namespace ff
