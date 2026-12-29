// De siluetas a una malla cerrada, y las fotos puestas encima.
#pragma once

#include "image3d/silhouette.h"

#include <optional>

namespace ff::image3d {

struct Views {
    Cutout front;
    std::optional<Cutout> side;  ///< Con el frente hacia la izquierda.
    std::optional<Cutout> back;
    std::optional<Cutout> top;   ///< Con el frente abajo.
};

struct ShapeOptions {
    float height = 1;     ///< Metros.
    int symmetric = -1;   ///< 1, sí; 0, no; -1, si ya casi lo es.
    float thickness = 1;  ///< Fondo, si solo se ve por delante: 1, el que pide la forma.
    float roundness = 1;  ///< 1: secciones redondas. 0: casi rectas.
    int detail = 160;     ///< Cubos del lado más largo.
    float hollow = 0;     ///< Grueso de la pared en metros si está vacío y abierto por arriba, como una taza. 0: macizo.
    bool relief = true;   ///< Con una sola foto, sacar el relieve con la IA.
};

/// Lo que se ha entendido de la forma; sirve también para probarlo.
struct ShapeInfo {
    bool turned = false;     ///< Se ha tomado por un objeto torneado, como un jarrón.
    bool symmetric = false;
    float width = 0, depth = 0;  ///< Metros.
};

/// Foto de un objeto torneado tomada un poco desde arriba, puesta como si se hubiera hecho a su altura.
struct Upright {
    Cutout photo;
    std::optional<Vec3> lining;  ///< Color de lo que se ve por la boca.
};
/// Nada si no es un objeto torneado o si ya está a su altura.
std::optional<Upright> upright(const Cutout& front);

/// Malla cerrada en metros, con la base en Y = 0 y el centro en X = Z = 0. Aún sin color.
/// `front` es la foto entera recortada, para el relieve; puede ser nula.
Geometry shapeFrom(const Views& views, const ShapeOptions& options, std::stop_token stop, const std::function<void(std::string)>& warn, ShapeInfo* info = nullptr);

/// Pone las fotos sobre la malla de shapeFrom(), en una sola imagen con las uniones fundidas.
/// `turned`: es un objeto torneado, y un dibujo parejo se puede envolver a su alrededor.
/// `hollow`: por dentro lleva el tono del borde, no el dibujo.
void paintFrom(Geometry& mesh, const Views& views, float roughness, std::stop_token stop, bool turned = false, bool hollow = false, std::optional<Vec3> lining = {});

}  // namespace ff::image3d
