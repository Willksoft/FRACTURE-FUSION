#pragma once

#include "ff/polygon.h"

#include <cstdint>
#include <unordered_map>

namespace ff {

/// Semiespacio que se conserva: puntos con normal · p <= offset.
struct Plane {
    Vec3d normal;
    double offset;
};

/// Malla de triángulos que recuerda de dónde sale cada punto y cada cara.
struct ClipMesh {
    std::vector<Vec3d> points;
    /// Origen de cada punto: un punto de la malla inicial (a == b) o uno nuevo
    /// sobre el segmento a-b, a una fracción t de a.
    struct Source {
        int32_t a, b;
        double t;
    };
    std::vector<int32_t> origin;  ///< Índice en `history` de cada punto.
    std::vector<Triangle> tris;
    std::vector<int32_t> sourcePrim;  ///< -1 en las caras creadas por un corte.
};

/// Recorta mallas cerradas con planos y tapa cada corte.
///
/// Cada punto está dentro o fuera, nunca «sobre el plano». Los triángulos
/// cortados comparten el punto nuevo de cada arista, de modo que el borde del
/// corte siempre forma lazos cerrados, incluso cuando el plano pasa justo por
/// vértices o caras.
class Clipper {
public:
    explicit Clipper(size_t sourcePointCount);

    /// Parte de `mesh` que queda a este lado del plano. Con `cap` a falso no se
    /// tapa el corte, que es lo que corresponde a una malla abierta.
    /// Devuelve falso si el plano no toca la malla y `out` no se ha escrito.
    bool clip(const ClipMesh& mesh, const Plane& plane, bool cap, ClipMesh& out);

    /// Procedencia de los puntos nuevos, en orden de creación.
    const std::vector<ClipMesh::Source>& history() const { return history_; }
    size_t sourcePointCount() const { return sourcePointCount_; }
    void reset() { history_.clear(); }

private:
    void capCut(const Plane& plane, ClipMesh& out);

    size_t sourcePointCount_;
    std::vector<ClipMesh::Source> history_;
    // Memoria de trabajo que se reutiliza entre cortes.
    std::vector<double> side_;
    std::vector<int32_t> remap_;
    std::vector<std::pair<int, int>> cutEdges_;
    std::unordered_map<uint64_t, int32_t> cutPoints_;
};

}  // namespace ff
