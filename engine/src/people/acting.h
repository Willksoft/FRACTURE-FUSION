#pragma once

#include "ff/math.h"

#include <string>
#include <vector>

namespace ff::people {

enum class Deed {
    Stand, Sit, Walk, Run, LookAt, LookAhead, Turn,
    // Gestos con las manos o la cabeza.
    Wave, Point, Nod, Shake, Shrug, Think, CrossArms, Talk, LooseArms,
    // Emociones.
    Calm, Happy, Sad, Angry, Afraid, Surprised, Serious, Disgust,
};

struct Order {
    double at = 0;  ///< Segundos.
    Deed deed = Deed::Stand;
    Vec3 point = Vec3::Zero();
    std::vector<Vec3> via;  ///< Por dónde pasa antes de llegar, al andar.
    double amount = 1;  ///< Grados del giro o fuerza de la emoción.
    double lasts = 0;   ///< Lo que se pide con «en»; 0, lo natural.
};

/// Lee la actuación, un renglón por orden. Lanza std::invalid_argument con el
/// número de renglón y lo que se puede escribir. Devuelve las órdenes por su hora.
std::vector<Order> readActing(const std::string& text);

/// Curva suave de 0 a 1, sin tirones al empezar ni al acabar.
inline float ease(double t) {
    const double x = t < 0 ? 0 : t > 1 ? 1 : t;
    return float(x * x * x * (x * (6 * x - 15) + 10));
}

/// Un pie en un momento.
struct Foot {
    Vec3 ground = Vec3::Zero();  ///< Bajo el tobillo.
    float heading = 0;           ///< Radianes.
    float pitch = 0;             ///< Positivo: con el talón levantado.
    float lift = 0;              ///< Altura añadida al pie en el aire.
    float load = 1;              ///< Cuánto peso lleva, de 0 a 1.
    float toes = 0;              ///< Cuánto se doblan los dedos, en radianes.
    float air = 0;               ///< 1 cuando va por el aire.
};

struct Stance {
    Vec3 root = Vec3::Zero();
    float heading = 0;
    float speed = 0;  ///< Metros por segundo.
    float run = 0;    ///< 0 andando, 1 corriendo.
    float beat = 0;   ///< Pasos dados; aumenta en 1 con cada pie que se apoya.
    float sit = 0;
    float bend = 0;   ///< Inclinación del tronco al sentarse o levantarse.
    Foot feet[2];     ///< Izquierdo y derecho.
};

/// Medidas de la persona que cuentan al andar.
struct Gait {
    float leg = 0.85f;    ///< De la cadera al tobillo.
    float height = 1.7f;
    double age = 30;
};

/// Dónde está el cuerpo y dónde apoya los pies en cada momento. Todo sale de
/// las órdenes: no hace falta calcular lo anterior.
class Path {
public:
    Path(const std::vector<Order>& orders, const Vec3& start, float heading, const Gait& gait);
    Stance at(double t) const;
    /// Cierto si a esa hora va andando, corriendo o girándose.
    bool moving(double t) const;

private:
    struct Leg {
        double from = 0, to = 0;   ///< `to` es cuando llega, aunque otra orden la interrumpa.
        Vec3 start = Vec3::Zero(), end = Vec3::Zero();
        float heading = 0, turn = 0;
        double turning = 0, delay = 0, up = 0, down = 0;
        double entry = 0, speed = 0;
        bool run = false;
        std::vector<Vec3> route;    ///< Del principio al final, con las curvas ya suaves.
        std::vector<float> along;   ///< Metros andados hasta cada punto.
        std::vector<float> bends;   ///< Rumbo al salir de cada punto, respecto al del principio.
        float length() const { return along.empty() ? 0.f : along.back(); }
        void follow(const std::vector<Vec3>& points);
        float walked(double t) const;
        Vec3 place(double t) const;
        float facing(double t) const;
        double pace(double t) const;
    };
    struct Step {
        int foot = 0;
        double lift = 0, land = 0;
        Vec3 ground = Vec3::Zero();
        float heading = 0;
        float stride = 0;  ///< Lo que avanza, en pasos normales.
        float run = 0;
        float push = 0;    ///< Con cuánto impulso sale, de 0 a 1.
    };
    struct Seat {
        double from = 0, to = 0;
        bool down = true;
    };
    void root(double t, Vec3& place, float& heading) const;
    void go(Leg leg);
    void walkTo(const Order& order);
    void sit(double at, bool down);
    void makeSteps();
    Foot foot(int which, double t) const;
    Vec3 anklePlace(const Vec3& root, float heading, int which, float width) const;

    Gait gait_;
    std::vector<Leg> legs_;
    std::vector<Seat> seats_;
    std::vector<Step> steps_[2];
    std::vector<double> landings_;
    Vec3 start_;
    float heading_ = 0;
};

}  // namespace ff::people
