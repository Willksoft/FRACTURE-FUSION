#pragma once

#include "ff/speech.h"
#include "people/acting.h"
#include "people/body.h"

namespace ff::people {

/// Lo que hace una persona, listo para preguntar por cualquier momento.
class Performance {
public:
    Performance(std::shared_ptr<const Body> body, std::vector<Order> orders, const Vec3& position, float heading, int seed);

    /// Puntos de la malla en ese segundo, con la boca como diga la voz.
    std::vector<Vec3> at(double t, const Mouth& mouth) const;

private:
    std::shared_ptr<const Body> body_;
    std::vector<Order> orders_;
    Path path_;
    uint64_t seed_;
    struct Aim {
        bool left = false;
        double lasts = 0;
    };
    std::vector<Aim> aims_;  ///< Con qué brazo señala y cuánto tiempo, por orden.
};

}  // namespace ff::people
