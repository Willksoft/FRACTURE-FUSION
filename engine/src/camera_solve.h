// Seguimiento de cámara: de los puntos que se siguen en un vídeo a dónde estaba la
// cámara en cada fotograma y dónde está cada punto en el espacio.
#pragma once

#include "ff/math.h"

#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace ff {

/// Fotograma reducido, con los colores como se ven en pantalla.
struct TrackFrame {
    int width = 0, height = 0;
    std::vector<Vec3> color;
};

/// Un punto de la escena seguido en fotogramas consecutivos.
struct Track {
    int first = 0;             ///< Fotograma en el que aparece, desde 0.
    std::vector<Vec2> places;  ///< En píxeles; el centro del primero es (0.5, 0.5).
    Vec3 color = Vec3::Zero();

    int end() const { return first + int(places.size()); }
};

/// Sigue por un vídeo esquinas repartidas por la imagen. Solo recuerda el último fotograma.
class FeatureTracker {
public:
    /// `wanted`: puntos que se siguen a la vez.
    explicit FeatureTracker(int wanted);
    ~FeatureTracker();
    /// Siguiente fotograma. Todos deben medir lo mismo.
    void add(const TrackFrame& frame);
    std::vector<Track> finish();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Cámara de un fotograma. Las filas de `rotation` son su derecha, su abajo y su
/// frente: un punto X se ve en `rotation * (X - center)`.
struct SolvedCamera {
    bool solved = false;
    Eigen::Matrix3d rotation = Eigen::Matrix3d::Identity();
    Vec3d center = Vec3d::Zero();
    double error = 0;  ///< Distancia media entre lo visto y lo calculado, en píxeles.

    Vec3d right() const { return Vec3d(rotation.row(0).transpose()); }
    Vec3d up() const { return Vec3d(-rotation.row(1).transpose()); }
    Vec3d forward() const { return Vec3d(rotation.row(2).transpose()); }
};

struct SolvedPoint {
    Vec3d position;
    int track = 0;     ///< Número de su Track.
    double error = 0;  ///< En píxeles.
};

struct CameraSolution {
    std::string problem;       ///< Por qué no hay solución; vacío si la hay.
    bool onlyTurns = false;    ///< La cámara gira sin desplazarse: no se sabe a qué distancia está nada.
    bool focalUnsure = false;  ///< Con este movimiento, la focal no se puede deducir.
    double focal = 0;          ///< En píxeles.
    double error = 0;          ///< Media de todos los puntos, en píxeles.
    double angle = 0;          ///< Grados entre las miradas a un punto; con muy pocos, la profundidad es dudosa.
    std::vector<SolvedCamera> cameras;  ///< Una por fotograma.
    std::vector<SolvedPoint> points;

    /// Dónde se ve un punto, en píxeles. Falso si queda detrás de la cámara.
    bool project(int frame, const Vec3d& position, Vec2d& pixel) const;
    double width = 0, height = 0;
};

/// `focal` en píxeles, o 0 para deducirla: es la misma en toda la toma. El mundo sale
/// con tamaño y posición cualesquiera; ver placeSolution(). Si se interrumpe, el
/// resultado no sirve.
CameraSolution solveCamera(const std::vector<Track>& tracks, int frames, double width, double height, double focal, const std::stop_token& stop = {});

/// Pone la escena de pie, sobre Y=0 y con los puntos en torno al origen; la primera
/// cámara mira hacia -Z. `distance` es la distancia normal de la cámara a los puntos.
/// Con `findGround`, se apoya en el plano que parezca el suelo; devuelve si lo hay.
bool placeSolution(CameraSolution& solution, double distance, bool findGround);

/// Campo de visión vertical en grados, y al revés.
double fovOfFocal(double focal, double height);
double focalOfFov(double degrees, double height);

}  // namespace ff
