#include "md5.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace ff {

std::string md5(std::string_view bytes) {
    static const std::array<uint32_t, 64> kSines = [] {
        std::array<uint32_t, 64> out{};
        for (size_t i = 0; i < 64; ++i) out[i] = uint32_t(std::floor(std::abs(std::sin(double(i + 1))) * 4294967296.0));
        return out;
    }();
    constexpr int kTurns[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    std::array<uint32_t, 4> state{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    const auto block = [&](const uint8_t* p) {
        std::array<uint32_t, 16> word{};
        for (size_t i = 0; i < 64; ++i) word[i / 4] |= uint32_t(p[i]) << (8 * (i % 4));
        auto [a, b, c, d] = state;
        for (size_t i = 0; i < 64; ++i) {
            const size_t round = i / 16;
            const uint32_t f = round == 0 ? (b & c) | (~b & d) : round == 1 ? (d & b) | (~d & c) : round == 2 ? b ^ c ^ d : c ^ (b | ~d);
            const size_t at = round == 0 ? i : round == 1 ? (5 * i + 1) % 16 : round == 2 ? (3 * i + 5) % 16 : 7 * i % 16;
            const uint32_t next = b + std::rotl(a + f + kSines[i] + word[at], kTurns[round][i % 4]);
            a = d, d = c, c = b, b = next;
        }
        state[0] += a, state[1] += b, state[2] += c, state[3] += d;
    };
    const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
    const size_t whole = bytes.size() / 64 * 64;
    for (size_t at = 0; at < whole; at += 64) block(data + at);
    std::array<uint8_t, 128> tail{};
    const size_t left = bytes.size() - whole, size = left < 56 ? 64 : 128;
    for (size_t i = 0; i < left; ++i) tail[i] = data[whole + i];
    tail[left] = 0x80;
    for (size_t i = 0; i < 8; ++i) tail[size - 8 + i] = uint8_t(uint64_t(bytes.size()) * 8 >> (8 * i));
    block(tail.data());
    if (size == 128) block(tail.data() + 64);
    std::string out;
    for (uint32_t v : state)
        for (int i = 0; i < 4; ++i)
            for (int half : {4, 0}) out += "0123456789abcdef"[v >> (8 * i + half) & 15];
    return out;
}

}  // namespace ff
