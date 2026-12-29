#pragma once

#include "ff/bvh.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64)
#define FF_SSE2 1
#include <emmintrin.h>
#else
#include <algorithm>
#endif

namespace ff {

/// Cuatro números a la vez. Con SSE2, que tienen todos los procesadores de 64 bits de PC.
struct Four {
#ifdef FF_SSE2
    __m128 v;
    Four(__m128 a) : v(a) {}
    explicit Four(float a) : v(_mm_set1_ps(a)) {}
    static Four load(const float* p) { return _mm_loadu_ps(p); }
    void store(float* p) const { _mm_storeu_ps(p, v); }
    friend Four operator+(Four a, Four b) { return _mm_add_ps(a.v, b.v); }
    friend Four operator-(Four a, Four b) { return _mm_sub_ps(a.v, b.v); }
    friend Four operator*(Four a, Four b) { return _mm_mul_ps(a.v, b.v); }
    friend Four operator/(Four a, Four b) { return _mm_div_ps(a.v, b.v); }
    friend Four least(Four a, Four b) { return _mm_min_ps(a.v, b.v); }
    friend Four most(Four a, Four b) { return _mm_max_ps(a.v, b.v); }
    /// Un bit por cada número en el que a <= b.
    friend int upTo(Four a, Four b) { return _mm_movemask_ps(_mm_cmple_ps(a.v, b.v)); }
    friend int below(Four a, Four b) { return _mm_movemask_ps(_mm_cmplt_ps(a.v, b.v)); }
#else
    std::array<float, 4> v;
    Four(std::array<float, 4> a) : v(a) {}
    explicit Four(float a) : v{a, a, a, a} {}
    static Four load(const float* p) { return std::array<float, 4>{p[0], p[1], p[2], p[3]}; }
    void store(float* p) const { std::copy(v.begin(), v.end(), p); }
    template <class Fn>
    static Four each(Four a, Four b, const Fn& fn) { return std::array<float, 4>{fn(a.v[0], b.v[0]), fn(a.v[1], b.v[1]), fn(a.v[2], b.v[2]), fn(a.v[3], b.v[3])}; }
    friend Four operator+(Four a, Four b) { return each(a, b, [](float x, float y) { return x + y; }); }
    friend Four operator-(Four a, Four b) { return each(a, b, [](float x, float y) { return x - y; }); }
    friend Four operator*(Four a, Four b) { return each(a, b, [](float x, float y) { return x * y; }); }
    friend Four operator/(Four a, Four b) { return each(a, b, [](float x, float y) { return x / y; }); }
    friend Four least(Four a, Four b) { return each(a, b, [](float x, float y) { return x < y ? x : y; }); }
    friend Four most(Four a, Four b) { return each(a, b, [](float x, float y) { return x > y ? x : y; }); }
    friend int upTo(Four a, Four b) { return int(a.v[0] <= b.v[0]) | int(a.v[1] <= b.v[1]) << 1 | int(a.v[2] <= b.v[2]) << 2 | int(a.v[3] <= b.v[3]) << 3; }
    friend int below(Four a, Four b) { return int(a.v[0] < b.v[0]) | int(a.v[1] < b.v[1]) << 1 | int(a.v[2] < b.v[2]) << 2 | int(a.v[3] < b.v[3]) << 3; }
#endif
};

/// Qué hacer con un choque: seguir como si no estuviera, quedarse con él y buscar
/// otros más cercanos, o parar.
enum class Meet { Pass, Keep, Stop };

/// Árbol de triángulos que prueba cuatro cajas o cuatro triángulos a la vez. Da los
/// mismos choques que ff::Bvh, y se puede ajustar cuando los puntos se mueven.
class RayTree {
public:
    void build(std::span<const Vec3> points, std::span<const std::array<int, 3>> triangles);
    /// Los mismos triángulos con los puntos en otro sitio. Si el árbol ha quedado
    /// demasiado torcido, lo rehace.
    void move(std::span<const Vec3> points, std::span<const std::array<int, 3>> triangles);
    bool empty() const { return nodes_.empty(); }

    /// Llama a fn(triángulo, t, u, v) con cada choque más cercano que `maxT`, en
    /// cualquier orden; Meet::Keep acorta `maxT`. Con `kNear`, de cerca a lejos por cajas.
    template <bool kNear, class Fn>
    void visit(const Ray& ray, float maxT, const Fn& fn) const;

private:
    struct alignas(16) Node {
        float lo[3][4], hi[3][4];
        int32_t child[4];  ///< Otro nodo, o ~ del primer paquete de una hoja.
        int32_t packs[4];  ///< Paquetes de una hoja; 0 si es un nodo, -1 si no hay nada.
    };
    struct alignas(16) Pack {
        float a[3][4], ab[3][4], ac[3][4];
        int32_t id[4];  ///< -1 en los huecos.
    };
    void fill(std::span<const Vec3> points, std::span<const std::array<int, 3>> triangles);
    float refit();

    std::vector<Node> nodes_;
    std::vector<Pack> packs_;
    float cost_ = 0;  ///< Trabajo medio de un rayo recién hecho el árbol.
};

template <bool kNear, class Fn>
void RayTree::visit(const Ray& ray, float maxT, const Fn& fn) const {
    if (nodes_.empty()) return;
    const auto safe = [](float d) { return 1 / (std::abs(d) < 1e-18f ? std::copysign(1e-18f, d) : d); };
    const float inverse[3] = {safe(ray.direction.x()), safe(ray.direction.y()), safe(ray.direction.z())};
    const bool back[3] = {inverse[0] < 0, inverse[1] < 0, inverse[2] < 0};
    const Four ix(inverse[0]), iy(inverse[1]), iz(inverse[2]), ox(ray.origin.x()), oy(ray.origin.y()), oz(ray.origin.z());
    const Four dx(ray.direction.x()), dy(ray.direction.y()), dz(ray.direction.z());
    const Four zero(0.f), one(1.f), wider(1.0000004f);
    struct Entry {
        int32_t node, packs;
        float t;
    };
    Entry stack[200];
    int size = 0;
    stack[size++] = {0, 0, 0};
    while (size > 0) {
        const Entry entry = stack[--size];
        if (entry.t > maxT) continue;
        if (entry.packs == 0) {
            const Node& n = nodes_[size_t(entry.node)];
            const auto side = [&](int k, bool deep) { return Four::load(back[k] != deep ? n.hi[k] : n.lo[k]); };
            const Four first = most(most((side(0, false) - ox) * ix, (side(1, false) - oy) * iy), most((side(2, false) - oz) * iz, zero));
            const Four last = least(least((side(0, true) - ox) * ix, (side(1, true) - oy) * iy), (side(2, true) - oz) * iz) * wider;
            int found = upTo(first, least(last, Four(maxT)));
            float t[4];
            first.store(t);
            const int base = size;
            for (int k = 0; k < 4; ++k) {
                if (!(found >> k & 1) || n.packs[k] < 0) continue;
                Entry e{n.child[k], n.packs[k], t[k]};
                int at = size++;
                if constexpr (kNear)
                    for (; at > base && stack[at - 1].t < e.t; --at) stack[at] = stack[at - 1];
                stack[at] = e;
            }
            continue;
        }
        for (int32_t i = 0; i < entry.packs; ++i) {
            const Pack& p = packs_[size_t(~entry.node + i)];
            const Four abx = Four::load(p.ab[0]), aby = Four::load(p.ab[1]), abz = Four::load(p.ab[2]);
            const Four acx = Four::load(p.ac[0]), acy = Four::load(p.ac[1]), acz = Four::load(p.ac[2]);
            const Four px = dy * acz - dz * acy, py = dz * acx - dx * acz, pz = dx * acy - dy * acx;
            const Four inv = one / (abx * px + aby * py + abz * pz);
            const Four sx = ox - Four::load(p.a[0]), sy = oy - Four::load(p.a[1]), sz = oz - Four::load(p.a[2]);
            const Four u = (sx * px + sy * py + sz * pz) * inv;
            const Four qx = sy * abz - sz * aby, qy = sz * abx - sx * abz, qz = sx * aby - sy * abx;
            const Four v = (dx * qx + dy * qy + dz * qz) * inv, t = (acx * qx + acy * qy + acz * qz) * inv;
            // Las comparaciones con valores imposibles (triángulos sin área) dan falso.
            int found = upTo(zero, u) & upTo(zero, v) & upTo(u + v, one) & below(zero, t) & below(t, Four(maxT));
            if (!found) continue;
            float ts[4], us[4], vs[4];
            t.store(ts), u.store(us), v.store(vs);
            for (int k = 0; k < 4; ++k) {
                if (!(found >> k & 1) || p.id[k] < 0 || !(ts[k] < maxT)) continue;
                const Meet what = fn(p.id[k], ts[k], us[k], vs[k]);
                if (what == Meet::Stop) return;
                if (what == Meet::Keep) maxT = ts[k];
            }
        }
    }
}

}  // namespace ff
