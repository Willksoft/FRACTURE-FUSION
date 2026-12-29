#pragma once

#include "formats/usd_stage.h"

#include <Eigen/Geometry>

#include <array>

namespace ff::formats::usd {

/// Los puntos de una escena USD en cualquier momento, y sus caras.
struct Scene : Rig {
    /// Un objeto del que cuelgan otros. Va siempre después de su padre.
    struct Node {
        int64_t parent = -1;
        struct Step {
            enum class Kind { Move, Scale, Turn, Orient, Matrix } kind = Kind::Move;
            std::string axes;  ///< «X», «ZYX»… o vacío si van los tres.
            bool inverse = false;
            Attr value;
        };
        std::vector<Step> steps;
        bool fresh = false;  ///< No se mueve con su padre.
        Attr visibility;
        int64_t crowd = -1;  ///< Es una copia de este reparto…
        size_t item = 0;     ///< …y este es su número.
    };
    /// Muchas copias repartidas por una lista de sitios.
    struct Crowd {
        Attr positions, turns, scales, hidden, ids;
    };
    struct Skeleton {
        size_t node = 0;
        std::vector<int64_t> parents;
        std::vector<Eigen::Matrix4d> inverseBind, rest;
        std::vector<int64_t> animated;  ///< Número de cada hueso en la animación, o -1.
        Attr moves, turns, scales, shapeWeights;
        std::vector<std::string> shapeNames;
    };
    /// Forma alternativa, entera en `weight`.
    struct Target {
        double weight = 1;
        std::vector<Vec3> offsets;
    };
    struct Blend {
        size_t channel = 0;
        std::vector<Target> targets;
        std::vector<int32_t> points;  ///< Los que cambian, o vacío si son todos.
    };
    struct Body {
        enum class Kind { Points, Cube, Sphere, Cylinder, Cone, Capsule, Plane } kind = Kind::Points;
        Attr points;
        std::array<Attr, 4> sizes;             ///< Radio o lado, alto, y de una cápsula, los dos radios.
        std::array<double, 4> usual{};         ///< Los que valen si el archivo no los dice.
        int axis = 2;
        bool moves = false;
        std::vector<Vec3> rest;  ///< En el primer fotograma, sin esqueleto.
        // Esqueleto.
        int64_t skeleton = -1;
        bool skinned = false;
        size_t influences = 0;
        bool rigid = false;  ///< Todos los puntos llevan los mismos huesos.
        std::vector<int32_t> joints;
        std::vector<float> weights;
        Eigen::Matrix4d bind = Eigen::Matrix4d::Identity();
        std::vector<Blend> blends;
        // Caras.
        std::vector<int32_t> starts{0}, vertices, material;
        std::vector<Vec2> uvs;
        std::vector<Vec3> colors;  ///< De los puntos sueltos, o vacío.
    };
    struct Shape {
        size_t body = 0, node = 0;
        size_t shown = 0;  ///< Objeto que dice si se ve.
        size_t base = 0;   ///< Número de su primer punto.
    };

    std::vector<Node> nodes;
    std::vector<Crowd> crowds;
    std::vector<Skeleton> skeletons;
    std::vector<Body> bodies;
    std::vector<Shape> shapes;
    size_t pointCount = 0;
    Eigen::Matrix4d world = Eigen::Matrix4d::Identity();  ///< A metros y con el eje de arriba en su sitio.
    double firstCode = 0, codesPerSecond = 24;

    struct Placed {
        std::vector<Eigen::Matrix4d> matrix;
        std::vector<uint8_t> visible;
    };
    Placed place(double time) const;
    std::vector<Eigen::Matrix4d> bones(const Skeleton& s, double time) const;
    /// Puntos de un cuerpo antes de colocarlo. Los que siguen a un esqueleto salen en el espacio de este.
    std::vector<Vec3> local(const Body& b, double time, const std::vector<Eigen::Matrix4d>& bones) const;
    /// `all`: también lo que está escondido, que si no se recoge en un punto.
    std::vector<Vec3> at(double time, bool all) const;
    std::vector<Vec3> pose(size_t clip, double seconds) const override;
};

/// Medidas de un cuerpo sencillo en un momento.
std::array<double, 4> sizesAt(const Scene::Body& b, double time);
/// Puntos de un cubo, esfera… con esas medidas, y sus caras si se piden.
std::vector<Vec3> solid(Scene::Body::Kind kind, const std::array<double, 4>& sizes, int axis, std::vector<int32_t>* starts = nullptr,
                        std::vector<int32_t>* vertices = nullptr);
/// Matriz de USD, que está escrita por columnas.
Eigen::Matrix4d matrixOf(const Value& v, size_t index = 0);

}  // namespace ff::formats::usd
