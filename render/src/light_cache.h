#pragma once

#include "ff/math.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace ff {

/// Recuerda cuánta luz sale de cada trozo de la escena, para no volver a
/// seguirla en cada rebote. Los trozos son dados, más grandes lejos de la cámara.
///
/// Mientras se traza una pasada solo se lee lo de las anteriores; lo nuevo se
/// suma con enteros y se junta en refresh(). Por eso el resultado no depende del
/// orden ni del número de hilos.
class LightCache {
public:
    explicit LightCache(const Vec3& eye = Vec3::Zero(), float smallest = 0.02f);

    void setEye(const Vec3& eye) { eye_ = eye; }
    /// Lado del trozo que contiene un punto.
    float sizeAt(const Vec3& p) const;
    /// Luz recordada, sin el color de la superficie. Falso si aún se sabe poco.
    bool find(const Vec3& p, const Vec3& normal, Vec3& light) const;
    void add(const Vec3& p, const Vec3& normal, const Vec3& light);
    /// Junta lo que se ha sumado. Cuantas menos muestras se recuerdan, antes se
    /// notan los cambios de luz.
    void refresh(float remembered);
    void clear();

private:
    struct Cell {
        std::atomic<uint64_t> key{0};
        std::atomic<int64_t> sum[3]{};
        std::atomic<int32_t> count{0};
        int32_t age = 0;  ///< Pasadas sin que nadie sume nada.
        float light[3]{}, samples = 0;
    };
    static constexpr size_t kCells = size_t(1) << 19;
    static constexpr int kTries = 24;
    uint64_t keyOf(const Vec3& p, const Vec3& normal) const;

    std::vector<Cell> cells_;
    Vec3 eye_;
    float smallest_;
};

}  // namespace ff
