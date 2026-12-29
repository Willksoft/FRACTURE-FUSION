// Resumen SHA-256, para comprobar lo que se descarga.
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace ff {

class Sha256 {
public:
    void add(const void* data, size_t size);
    /// Sesenta y cuatro cifras hexadecimales en minúscula. Después no se puede añadir nada más.
    std::string finish();

private:
    void block(const uint8_t* p);
    std::array<uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<uint8_t, 64> waiting_{};
    uint64_t size_ = 0;
};

}  // namespace ff
