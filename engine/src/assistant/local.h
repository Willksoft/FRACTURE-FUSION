#pragma once

#include <stop_token>
#include <string>

namespace ff::assistant {

/// Servidor del modelo que está en el equipo. Solo escucha en el propio equipo.
struct Running {
    std::string url, key;
};
/// Lo pone en marcha si hace falta y espera a que esté listo. Se cierra con el programa.
Running running(std::stop_token stop);

}  // namespace ff::assistant
