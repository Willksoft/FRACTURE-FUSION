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

/// Malla que se va recortando y recuerda de dónde sale cada punto y cada cara.
///
/// Una cara plana puede tener varios lazos: contornos y huecos. Mantenerla
/// entera durante todos los cortes evita trocearla una y otra vez.
struct ClipMesh {
    struct Face {
        int32_t firstLoop;
        int32_t sourcePrim;  ///< -1 en las caras creadas por un corte.
        Vec3d normal;        ///< Solo en las caras creadas por un corte.
    };

    std::vector<Vec3d> points;
    std::vector<int32_t> origin;     ///< Procedencia de cada punto; ver Clipper::history.
    std::vector<Face> faces;
    std::vector<int32_t> loopStart{0};  ///< Primer vértice de cada lazo, más el total al final.
    std::vector<int32_t> vertices;

    size_t loopCount() const { return loopStart.size() - 1; }
    size_t loopEnd(size_t face) const {
        return face + 1 < faces.size() ? size_t(faces[face + 1].firstLoop) : loopCount();
    }
    std::span<const int32_t> loop(size_t i) const {
        return std::span(vertices).subspan(size_t(loopStart[i]), size_t(loopStart[i + 1] - loopStart[i]));
    }
    void addFace(int32_t sourcePrim, const Vec3d& normal = Vec3d::Zero()) {
        faces.push_back({int32_t(loopCount()), sourcePrim, normal});
    }
    void closeLoop() { loopStart.push_back(int32_t(vertices.size())); }
    void clear();
};

/// Recorta mallas cerradas con planos y tapa cada corte.
///
/// Cada punto está dentro o fuera, nunca «sobre el plano». Las caras vecinas
/// comparten el punto nuevo de cada arista cortada, de modo que el borde del
/// corte siempre forma lazos cerrados, incluso cuando el plano pasa justo por
/// vértices o caras.
class Clipper {
public:
    /// Punto nuevo sobre el segmento a-b, a una fracción t de a. Los índices
    /// menores que sourcePointCount son puntos de la malla inicial y el resto,
    /// entradas anteriores de esta misma lista.
    struct Source {
        int32_t a, b;
        double t;
    };

    explicit Clipper(size_t sourcePointCount) : sourcePointCount_(sourcePointCount) {}

    /// Deja en `out` la parte de `mesh` que queda a este lado del plano. Con
    /// `cap` a falso no tapa el corte, que es lo que corresponde a una malla abierta.
    /// Devuelve falso, sin tocar `out`, si el plano no quita nada.
    bool clip(const ClipMesh& mesh, const Plane& plane, bool cap, ClipMesh& out);

    const std::vector<Source>& history() const { return history_; }

private:
    int32_t keepPoint(const ClipMesh& mesh, int32_t i, ClipMesh& out);
    int32_t cutPoint(const ClipMesh& mesh, int32_t i, int32_t j, ClipMesh& out);
    void clipFace(const ClipMesh& mesh, size_t face, ClipMesh& out);
    void capCut(const Plane& plane, ClipMesh& out);

    /// Tramo de un lazo que queda dentro, desde que entra hasta que sale.
    struct Chain {
        std::vector<int32_t> vertices;
        size_t next = 0;  ///< Tramo con el que enlaza a lo largo del corte.
    };

    size_t sourcePointCount_;
    std::vector<Source> history_;
    // Memoria de trabajo que se reutiliza entre cortes.
    std::vector<double> side_;
    std::vector<int32_t> remap_;
    std::unordered_map<uint64_t, int32_t> cutPoints_;
    std::vector<std::pair<int32_t, int32_t>> cutEdges_;
    std::vector<Chain> chains_;
};

}  // namespace ff
