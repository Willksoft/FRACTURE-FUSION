#pragma once

#include "ff/graph.h"

namespace ff::screenplay {

/// Un sitio donde puede ponerse alguien.
struct Spot {
    Vec3 at = Vec3::Zero();  ///< Los pies.
    float turn = 0;
};

/// Un decorado: sus nodos, dónde se colocan las personas y por dónde se mueve la cámara.
struct Place {
    std::string label;
    struct Thing {
        std::string type, name;
        ParamMap params;
    };
    std::vector<Thing> things;
    std::vector<Spot> stands, seats;
    std::vector<Vec3> surfaces;  ///< Sitios para dejar objetos.
    Vec3 door = Vec3(2.55f, 0, 1.3f);
    Vec3 walkMin = Vec3(-2.4f, 0, 0.1f), walkMax = Vec3(2.6f, 0, 2.2f);
    Vec3 wideCamera = Vec3(1.6f, 1.5f, 4.2f), wideTarget = Vec3(-0.15f, 0.95f, -0.8f);
    float wideFov = 40;
    Vec3 cameraMin = Vec3(-2.7f, 0.25f, -2.1f), cameraMax = Vec3(2.7f, 2.4f, 4.6f);
    ParamMap light;  ///< Del nodo «Escena».
    std::string ambience;  ///< Sonido de fondo, descrito.
    std::string ground = "madera";  ///< Cómo suenan los pasos.
    bool guessed = false;
};

/// El decorado que mejor encaja con «COCINA», «NOCHE».
Place placeFor(const std::string& name, const std::string& hour, bool inside);

}  // namespace ff::screenplay
