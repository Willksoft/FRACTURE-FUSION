#pragma once

#include "ff/math.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ff {

struct Ray {
    Vec3 origin = Vec3::Zero(), direction = Vec3::UnitZ();
    float maxT = std::numeric_limits<float>::max();
};

struct RayHit {
    float t = std::numeric_limits<float>::max();
    int32_t triangle = -1;
    float u = 0, v = 0;  ///< Peso del segundo y del tercer vértice.
    explicit operator bool() const { return triangle >= 0; }
};

/// Árbol de cajas. Sirve para cualquier forma de la que se conozca su caja.
class BoxTree {
public:
    BoxTree() = default;
    explicit BoxTree(std::span<const Bounds> boxes);

    bool empty() const { return nodes_.empty(); }
    /// Orden en que se visitan las formas; conviene guardarlas así.
    const std::vector<int32_t>& order() const { return order_; }

    /// Llama a fn(primera, última, maxT) con las hojas que cruza el rayo, de cerca
    /// a lejos. `fn` acorta maxT si encuentra un choque y devuelve cierto para parar.
    template <class Fn>
    void visit(const Ray& ray, float& maxT, const Fn& fn) const;

    /// Llama a fn(primera, última, maxD2) con las hojas que quedan a menos de
    /// `maxD2` del punto, en distancia al cuadrado. `fn` lo acorta al encontrar algo.
    template <class Fn>
    void visitNear(const Vec3& p, float& maxD2, const Fn& fn) const;

private:
    struct Node {
        Vec3 lo, hi;
        int32_t first = 0;  ///< Primera forma de una hoja, o segundo hijo de una rama.
        int32_t count = 0;  ///< 0 en las ramas; el primer hijo es el nodo siguiente.
    };
    std::vector<Node> nodes_;
    std::vector<int32_t> order_;
};

/// Árbol para lanzar rayos contra una malla de triángulos.
class Bvh {
public:
    Bvh() = default;
    Bvh(const std::vector<Vec3>& points, const std::vector<std::array<int, 3>>& triangles);

    bool empty() const { return tris_.empty(); }
    /// Primer choque del rayo, por cualquiera de las dos caras.
    RayHit closest(const Ray& ray) const;
    /// Cierto si hay algo entre el origen y `maxT`.
    bool blocked(const Ray& ray) const;

private:
    struct Tri {
        Vec3 a, ab, ac;
        int32_t id;
    };
    template <bool kAny>
    RayHit trace(const Ray& ray) const;

    BoxTree tree_;
    std::vector<Tri> tris_;
};

template <class Fn>
void BoxTree::visit(const Ray& ray, float& maxT, const Fn& fn) const {
    if (nodes_.empty()) return;
    constexpr float kMiss = std::numeric_limits<float>::infinity();
    const Vec3 inverse = ray.direction.cwiseInverse();
    const auto enter = [&](const Node& n) {
        float first = 0, last = maxT;
        for (int k = 0; k < 3; ++k) {
            const float a = (n.lo[k] - ray.origin[k]) * inverse[k], b = (n.hi[k] - ray.origin[k]) * inverse[k];
            // Escrito así, un NaN (rayo en el plano de la caja) no descarta nada.
            first = std::max(first, std::min(a, b));
            last = std::min(last, std::max(a, b) * 1.0000004f);
        }
        return first <= last ? first : kMiss;
    };
    std::array<std::pair<int32_t, float>, 130> stack;
    size_t size = 0;
    if (const float t = enter(nodes_[0]); t < kMiss) stack[size++] = {0, t};
    while (size > 0) {
        const auto [index, distance] = stack[--size];
        if (distance > maxT) continue;
        const Node& node = nodes_[size_t(index)];
        if (node.count > 0) {
            if (fn(node.first, node.first + node.count, maxT)) return;
            continue;
        }
        const int32_t left = index + 1, right = node.first;
        const float a = enter(nodes_[size_t(left)]), b = enter(nodes_[size_t(right)]);
        // El más cercano se visita antes: suele descartar al otro.
        const bool leftFirst = a <= b;
        if (std::max(a, b) < kMiss) stack[size++] = leftFirst ? std::pair{right, b} : std::pair{left, a};
        if (std::min(a, b) < kMiss) stack[size++] = leftFirst ? std::pair{left, a} : std::pair{right, b};
    }
}

template <class Fn>
void BoxTree::visitNear(const Vec3& p, float& maxD2, const Fn& fn) const {
    if (nodes_.empty()) return;
    const auto gap = [&](const Node& n) { return (n.lo - p).cwiseMax(p - n.hi).cwiseMax(0.f).squaredNorm(); };
    std::array<std::pair<int32_t, float>, 130> stack;
    size_t size = 0;
    stack[size++] = {0, gap(nodes_[0])};
    while (size > 0) {
        const auto [index, distance] = stack[--size];
        if (distance > maxD2) continue;
        const Node& node = nodes_[size_t(index)];
        if (node.count > 0) {
            fn(node.first, node.first + node.count, maxD2);
            continue;
        }
        const int32_t left = index + 1, right = node.first;
        const float a = gap(nodes_[size_t(left)]), b = gap(nodes_[size_t(right)]);
        const bool leftFirst = a <= b;
        stack[size++] = leftFirst ? std::pair{right, b} : std::pair{left, a};
        stack[size++] = leftFirst ? std::pair{left, a} : std::pair{right, b};
    }
}

}  // namespace ff
