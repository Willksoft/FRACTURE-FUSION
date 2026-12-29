#pragma once

#include "formats/formats.h"

#include <Eigen/Geometry>

namespace ff::formats {

/// Objetos, pieles y animaciones de un GLTF, ya fuera del texto del archivo.
struct GltfRig : Rig {
    struct Node {
        int64_t parent = -1;
        std::vector<size_t> children;
        Vec3d move = Vec3d::Zero(), scale = Vec3d::Ones();
        Eigen::Quaterniond turn = Eigen::Quaterniond::Identity();
        bool fixed = false;  ///< Trae una matriz en vez de los tres valores: no se anima.
        Eigen::Matrix4d matrix = Eigen::Matrix4d::Identity();
        std::vector<double> weights;  ///< De cada forma alternativa.
    };
    struct Skin {
        std::vector<size_t> joints;
        std::vector<Eigen::Matrix4d> inverse;
    };
    /// Puntos seguidos que se mueven con un objeto o con una piel.
    struct Piece {
        size_t node = 0, base = 0;
        std::vector<Vec3> points;
        int64_t skin = -1;
        size_t influences = 0;  ///< Huesos por punto.
        std::vector<uint32_t> joints;
        std::vector<float> weights;
        std::vector<std::vector<Vec3>> shapes;  ///< Cuánto mueve cada forma alternativa a cada punto.
    };
    struct Channel {
        enum class Path { Move, Turn, Scale, Weights } path = Path::Move;
        enum class Mode { Linear, Step, Cubic } mode = Mode::Linear;
        size_t node = 0, width = 3;
        std::vector<double> times, values;

        void sample(double t, double* out) const;
    };

    std::vector<Node> nodes;
    std::vector<size_t> order;  ///< Cada objeto, después de aquel del que cuelga.
    std::vector<Skin> skins;
    std::vector<Piece> pieces;
    std::vector<std::vector<Channel>> animations;
    size_t pointCount = 0;

    /// Deja `order` preparado. Lanza CookError si los objetos cuelgan en círculo.
    void sortNodes();
    /// Lugar de cada objeto. `posed` son los objetos ya animados.
    std::vector<Eigen::Matrix4d> places(const std::vector<Node>& posed) const;
    std::vector<Vec3> pose(size_t clip, double seconds) const override;
    /// Puntos sin animar.
    std::vector<Vec3> rest() const { return shaped(nodes); }

private:
    std::vector<Vec3> shaped(const std::vector<Node>& posed) const;
};

}  // namespace ff::formats
