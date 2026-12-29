// El lenguaje de «Objeto por piezas», para quien necesite leerlo o hacer sus piezas de una en una.
#pragma once

#include "ff/look.h"

#include <functional>
#include <string>

namespace ff::nodes::parts {

struct Surface {
    Material material = [] {
        Material m;
        m.color = Vec3(0.6f, 0.6f, 0.6f), m.roughness = 0.5f;
        return m;
    }();
    float meters = 1;
};

struct Piece {
    std::string shape;
    std::vector<float> n;
    Surface surface;
    float round = -1;
    Vec3 turn = Vec3::Zero();  ///< Grados: inclina (X), gira (Y), ladea (Z).
    int copies = 1;
    Vec3 step = Vec3::Zero();
    bool mirror = false;
};

/// Se llama con la explicación cuando algo está mal escrito. Tiene que lanzar una excepción.
using Complain = std::function<void(const std::string&)>;

/// Lee un renglón que no esté vacío.
Piece parse(const std::string& line, const Complain& wrong);
/// La pieza en su sitio, con sus repeticiones y su reflejo.
Geometry made(const Piece& piece, const Complain& wrong);

}  // namespace ff::nodes::parts
