#pragma once

#include "ff/geometry.h"
#include "ff/nearest.h"

#include <array>
#include <optional>
#include <stop_token>
#include <vector>

namespace ff {

/// Obstáculo sólido o lámina que se mueve de un fotograma al siguiente.
class SoftObstacle {
public:
    /// Empieza un fotograma. Si la malla tiene los mismos puntos que en el
    /// anterior, se mueve poco a poco; si no, salta a la nueva.
    void set(const Geometry& now);
    void move(float t);  ///< De 0 (fotograma anterior) a 1 (el actual).
    bool empty() const { return !nearest_; }

    struct Touch {
        Vec3 normal = Vec3::Zero(), motion = Vec3::Zero();  ///< Movimiento de la superficie en este paso.
        float distance = 0;                                 ///< Negativa si el punto está dentro.
    };
    /// `before` es de dónde viene el punto: decide de qué lado está de una lámina.
    std::optional<Touch> touch(const Vec3& p, const Vec3& before, float thickness) const;

private:
    Geometry shape_;
    std::vector<Vec3> from_, to_, previous_, normals_;
    std::vector<std::array<int32_t, 3>> tris_;
    std::optional<Nearest> nearest_;
    Bounds bounds_;
    bool closed_ = false, moving_ = false;
};

struct SoftSettings {
    Vec3 gravity{0, -9.81f, 0}, wind = Vec3::Zero();
    bool ground = true;
    float groundHeight = 0, friction = 0.4f, damping = 0.5f, thickness = 0.01f;
    float inflate = 0;     ///< Presión interior, en N/m².
    float airDrag = 0;     ///< Cuánto agarra el aire a las caras.
    float tear = 0;        ///< Estiramiento que rompe la tela. 0: no se rompe.
    float plastic = 0;     ///< De 0 (recupera la forma) a 1 (se queda como esté).
    bool selfCollide = true;
    int substeps = 20;
};

/// Partículas unidas por enlaces que se resisten a cambiar de longitud (XPBD).
/// Sirve para telas y, con una rejilla de enlaces, para cuerpos blandos.
class SoftWorld {
public:
    struct Link {
        int32_t a, b;
        float rest, compliance;
        bool edge = false;  ///< Arista de la tela: por ella se puede romper.
    };
    /// Punto de la superficie de un cuerpo, que se mueve con ocho partículas.
    struct Skin {
        std::array<int32_t, 8> nodes;
        std::array<float, 8> weights;
    };

    std::vector<Vec3> x, v, rest, goal;       ///< `goal`: a dónde van las sujetas.
    std::vector<float> w;                     ///< Inverso de la masa; 0 en las sujetas.
    std::vector<float> radius;                ///< Para chocar entre partículas; 0 no choca.
    std::vector<int32_t> body;                ///< Las del mismo cuerpo no chocan. Vacío en las telas.
    std::vector<Link> links;
    /// Tetraedro que no puede perder más de la mitad de su volumen.
    struct Cell {
        std::array<int32_t, 4> nodes;
        float volume;  ///< Seis veces el de verdad.
    };
    std::vector<Cell> cells;
    std::vector<Skin> skin;                   ///< Vacío en las telas: chocan sus propias partículas.
    std::vector<std::array<int32_t, 3>> tris; ///< Caras de la tela, para el aire y la presión.

    // Solo para romper telas.
    std::vector<int32_t> starts, corners;     ///< Caras de la tela tal como llegaron.
    std::vector<int32_t> row;                 ///< Punto original de cada partícula.
    float density = 0.2f, stretch = 0, bend = 0;

    /// Crea enlaces, triángulos y masas a partir de `starts` y `corners`.
    void buildCloth();
    /// Suelta lo que estaba sujeto. En las telas recalcula las masas.
    void releaseAll();
    /// Avanza un fotograma.
    void step(float seconds, const SoftSettings& settings, SoftObstacle& obstacle, std::stop_token stop);

private:
    void solveLinks(float dt);
    void keepVolume();
    void yield(float dt, float plastic);
    void pushFromAir(float dt, const SoftSettings& s);
    void collide(const SoftSettings& s, const SoftObstacle& obstacle, const std::stop_token& stop);
    void separate(const std::stop_token& stop);
    bool tearApart(float limit);

    std::vector<Vec3> before_;
    std::vector<float> force_;  ///< Lo que ha tirado cada enlace en este paso.
    std::vector<char> held_;
};

}  // namespace ff
