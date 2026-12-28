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

/// Une en uno solo los puntos que están a menos de `distance`, y quita las
/// caras que se quedan sin superficie.
Geometry welded(const Geometry& geometry, float distance);

/// Mezcla de filas: cada fila nueva suma las antiguas con su peso. Los números
/// enteros, como el de pieza, no se mezclan: se copian de la primera.
struct RowMix {
    std::vector<int32_t> starts{0}, rows;
    std::vector<float> weights;
    void add(int32_t row, float weight) { rows.push_back(row), weights.push_back(weight); }
    void close() { starts.push_back(int32_t(rows.size())); }
    size_t size() const { return starts.size() - 1; }
};
AttributeTable mixed(const AttributeTable& table, const RowMix& mix);

}  // namespace ff
