#include "ai/multiply.h"

#include <algorithm>
#include <cstring>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#define FF_AVX2
#else
#define FF_AVX2 __attribute__((target("avx2,fma")))
#endif
#endif

namespace ff::ai {

#ifdef FF_AVX2

bool fastMultiply() {
    static const bool has = [] {
#ifdef _MSC_VER
        int info[4];
        __cpuid(info, 0);
        if (info[0] < 7) return false;
        __cpuid(info, 1);
        const bool fma = info[2] >> 12 & 1, saves = info[2] >> 27 & 1;
        if (!fma || !saves || (_xgetbv(0) & 6) != 6) return false;
        __cpuidex(info, 7, 0);
        return bool(info[1] >> 5 & 1);
#else
        return bool(__builtin_cpu_supports("avx2")) && bool(__builtin_cpu_supports("fma"));
#endif
    }();
    return has;
}

namespace {

constexpr int kStrip = 16;   // columnas que caben en dos registros
constexpr int kDeep = 320;   // filas de `b` que se usan seguidas: caben en la primera caché

/// Suma a `Rows` filas de `c` el producto por una tira de dieciséis columnas.
template <int Rows>
FF_AVX2 void strip(const float* a, int stride, const float* b, int inner, float* c, int across) {
    __m256 low[Rows], high[Rows];
    for (int r = 0; r < Rows; ++r) {
        low[r] = _mm256_loadu_ps(c + r * across);
        high[r] = _mm256_loadu_ps(c + r * across + 8);
    }
    for (int i = 0; i < inner; ++i, b += kStrip) {
        const __m256 x = _mm256_loadu_ps(b), y = _mm256_loadu_ps(b + 8);
        for (int r = 0; r < Rows; ++r) {
            const __m256 k = _mm256_broadcast_ss(a + r * stride + i);
            low[r] = _mm256_fmadd_ps(k, x, low[r]);
            high[r] = _mm256_fmadd_ps(k, y, high[r]);
        }
    }
    for (int r = 0; r < Rows; ++r) {
        _mm256_storeu_ps(c + r * across, low[r]);
        _mm256_storeu_ps(c + r * across + 8, high[r]);
    }
}

}  // namespace

void multiply(const float* a, const float* b, float* c, int rows, int inner, int columns) {
    const int strips = (columns + kStrip - 1) / kStrip, across = strips * kStrip;
    thread_local std::vector<float> packed, out;
    packed.resize(size_t(kDeep) * size_t(across));
    out.assign(size_t(rows) * size_t(across), 0.f);
    for (int from = 0; from < inner; from += kDeep) {
        const int deep = std::min(kDeep, inner - from);
        // Las columnas de cada tira, juntas en la memoria.
        for (int s = 0; s < strips; ++s) {
            const int first = s * kStrip, count = std::min(kStrip, columns - first);
            float* to = packed.data() + size_t(s) * size_t(deep) * kStrip;
            for (int i = 0; i < deep; ++i, to += kStrip) {
                std::memcpy(to, b + size_t(from + i) * size_t(columns) + first, size_t(count) * sizeof(float));
                std::fill(to + count, to + kStrip, 0.f);
            }
        }
        for (int s = 0; s < strips; ++s) {
            const float* tight = packed.data() + size_t(s) * size_t(deep) * kStrip;
            int r = 0;
            const auto row = [&](int n) { return a + size_t(n) * size_t(inner) + from; };
            const auto place = [&](int n) { return out.data() + size_t(n) * size_t(across) + s * kStrip; };
            for (; r + 6 <= rows; r += 6) strip<6>(row(r), inner, tight, deep, place(r), across);
            switch (rows - r) {
                case 5: strip<5>(row(r), inner, tight, deep, place(r), across); break;
                case 4: strip<4>(row(r), inner, tight, deep, place(r), across); break;
                case 3: strip<3>(row(r), inner, tight, deep, place(r), across); break;
                case 2: strip<2>(row(r), inner, tight, deep, place(r), across); break;
                case 1: strip<1>(row(r), inner, tight, deep, place(r), across); break;
                default: break;
            }
        }
    }
    for (int r = 0; r < rows; ++r) std::memcpy(c + size_t(r) * size_t(columns), out.data() + size_t(r) * size_t(across), size_t(columns) * sizeof(float));
}

#else

bool fastMultiply() { return false; }
void multiply(const float*, const float*, float*, int, int, int) {}

#endif

}  // namespace ff::ai
