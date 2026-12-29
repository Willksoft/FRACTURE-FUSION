#pragma once

#include "ff/create.h"

#include <functional>

/// Del guion a la película: lee un guion en español corriente y monta una red de nodos
/// con decorados, personas, voces, cámaras y cortes. Todo se puede cambiar después.
namespace ff::screenplay {

enum class LineType { Action, Dialogue, Shot, Transition, Music, Sound };

struct Line {
    LineType type = LineType::Action;
    std::string who;   ///< En los diálogos, quién habla.
    std::string how;   ///< Acotación: «(triste)».
    std::string text;
    int number = 0;    ///< Renglón del guion, desde 1.
};

struct Scene {
    bool inside = true;
    std::string place, time;  ///< Como están escritos: «SALÓN», «NOCHE».
    std::vector<Line> lines;
    int number = 0;
};

struct Script {
    std::string title;
    std::vector<create::Person> cast;
    std::vector<Scene> scenes;
    std::vector<std::string> notes;  ///< Lo que se ha supuesto, para que se pueda corregir.
};

/// Nunca falla: lo que no reconoce es una acción.
Script read(std::string_view text);

struct Options {
    int fps = 24;
    /// Segundos que tarda en decirse una frase. Si falta, se pregunta a la voz.
    std::function<double(const std::string& text, const std::string& voice, double speed)> speech;
};

/// Un plano ya decidido.
struct Shot {
    int scene = 0;
    double from = 0, seconds = 0;  ///< Dentro de su escena.
    std::string name;              ///< «Primer plano de Ana».
    std::string entry = "corte";   ///< Como en el nodo Película: «corte», «fundido 0,8», «negro 1».
    Vec3 camera = Vec3::Zero(), target = Vec3::Zero(), cameraEnd = Vec3::Zero();
    float fov = 35, aperture = 0;
};

struct Film {
    Graph graph;
    std::vector<Shot> shots;
    double seconds = 0;
    std::vector<std::string> notes;
};

/// Lanza std::runtime_error si el guion no tiene nada que rodar.
Film direct(const Script& script, const Options& options = {}, const Registry& registry = Registry::builtin());

/// Un guion corto de muestra que se entiende entero.
std::string_view sample();

}  // namespace ff::screenplay
