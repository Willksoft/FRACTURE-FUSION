#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace ff {

/// Mezclador de 64 bits (el final de splitmix64).
constexpr uint64_t mix64(uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

class Hasher {
public:
    void add(uint64_t value) { state_ = mix64(state_ * 0x9e3779b97f4a7c15ull + value + 1); }
    void add(double value) {
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        add(bits);
    }
    void add(std::string_view text) {
        add(uint64_t(text.size()));
        for (char c : text) add(uint64_t(static_cast<unsigned char>(c)));
    }
    void add(const std::string& text) { add(std::string_view(text)); }
    uint64_t value() const { return state_; }

private:
    uint64_t state_ = 0x51ed270b9f8a3c11ull;
};

}  // namespace ff
