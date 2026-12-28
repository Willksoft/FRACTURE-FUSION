#pragma once

#include "ff/geometry.h"
#include "ff/polygon.h"

namespace ff {

/// Malla de triángulos en doble precisión para los cálculos geométricos.
struct TriMesh {
    std::vector<Vec3d> points;
    std::vector<Triangle> tris;
    std::vector<int32_t> sourcePrim;  ///< Cara de la que sale cada triángulo.
};

TriMesh triangulate(const Geometry& geometry);

/// Cierto si toda arista se recorre tantas veces en un sentido como en el otro,
/// es decir, si la malla encierra un volumen sin agujeros.
bool isClosed(std::span<const Triangle> tris);
bool isClosed(const Geometry& geometry);

double signedVolume(std::span<const Vec3d> points, std::span<const Triangle> tris);
double signedVolume(const Geometry& geometry);

/// Normal de cada punto, promediando sus caras según el área.
std::vector<Vec3> pointNormals(const Geometry& geometry);

/// Normal de cada esquina de cada triángulo, en el orden de `mesh`. Las aristas
/// con más de `smoothAngle` grados se ven duras, y los cortes, planos.
std::vector<Vec3> cornerNormals(const Geometry& geometry, const TriMesh& mesh, float smoothAngle = 40);

struct Pieces {
    std::vector<int32_t> ofPoint;
    std::vector<int32_t> ofPrim;
    int32_t count = 0;
};

/// Partes de la malla que no comparten ningún punto entre sí.
Pieces connectedPieces(const Geometry& geometry);

}  // namespace ff
