#pragma once

#include "ff/graph.h"
#include "ff/render/film_renderer.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>

namespace ff {

class SequenceWriter;

struct FilmJobOptions {
    FilmOptions image;             ///< El ritmo es el del proyecto.
    std::filesystem::path output;  ///< Vídeo (mp4 o avi) o imágenes numeradas.
    int first = 1, last = 0;       ///< 0: hasta el final de la línea de tiempo.
    int part = 1, parts = 1;       ///< Para repartir la película entre varios ordenadores.
};

/// Hace la película de un nodo y la guarda.
///
/// Cada fotograma terminado queda en una carpeta junto a la salida. Si algo se
/// interrumpe, otro FilmJob igual sigue por donde iba. Si el proyecto ha cambiado,
/// repite solo los fotogramas a los que les afecta. Varios ordenadores que
/// comparten la carpeta pueden hacer una parte cada uno; después, un FilmJob sin
/// partes junta la película.
class FilmJob {
public:
    /// Lanza std::invalid_argument si algo no tiene sentido, y std::runtime_error
    /// si no se podría guardar.
    FilmJob(Graph graph, NodeId target, std::filesystem::path baseDir, FilmJobOptions options);
    ~FilmJob();

    struct Progress {
        int frame = 0;            ///< El que se acaba de terminar.
        int done = 0, total = 0;  ///< Fotogramas de esta parte.
        int reused = 0;           ///< De ellos, los que ya estaban hechos de otra vez.
        double secondsLeft = -1;  ///< Negativo si aún no se sabe.
        bool joining = false;     ///< Ya están todos: se está guardando el vídeo.
    };
    using Watch = std::function<void(const Progress&)>;

    /// Lanza std::runtime_error si algo falla o se interrumpe; lo hecho se conserva.
    /// Devuelve cierto si la película queda guardada, y falso si solo se ha hecho una parte.
    bool run(const Watch& watch = {}, std::stop_token stop = {});

    /// Se llama antes de añadir la primera imagen al archivo de salida: aquí se le da
    /// el sonido. Los segundos son los que abarca lo que se guarda, desde el principio de la película.
    std::function<void(SequenceWriter& writer, double from, double to)> beforeImages = {};

    /// Carpeta con los fotogramas hechos. Se puede borrar cuando ya no se vaya a cambiar nada.
    std::filesystem::path folder() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ff
