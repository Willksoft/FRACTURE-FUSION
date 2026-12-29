#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ff {

/// Descomprime un bloque LZ4 sin cabecera, como los de USD y VDB. `size` es lo
/// que debe ocupar como mucho. Lanza std::runtime_error si está dañado.
inline std::string lz4Block(std::string_view in, size_t size) {
    const auto damaged = [] { return std::runtime_error("El archivo está cortado o dañado"); };
    std::string out;
    out.reserve(size);
    size_t at = 0;
    const auto byte = [&] {
        if (at >= in.size()) throw damaged();
        return size_t(uint8_t(in[at++]));
    };
    const auto length = [&](size_t n) {
        if (n == 15)
            for (size_t more = 255; more == 255;) n += more = byte();
        return n;
    };
    while (at < in.size()) {
        const size_t token = byte(), literals = length(token >> 4);
        if (literals > in.size() - at || literals > size - out.size()) throw damaged();
        out.append(in.substr(at, literals));
        at += literals;
        if (at == in.size()) break;  // el último trozo no copia nada
        const size_t low = byte(), back = low | byte() << 8, count = length(token & 15) + 4;
        if (back == 0 || back > out.size() || count > size - out.size()) throw damaged();
        const size_t from = out.size() - back;
        for (size_t k = 0; k < count; ++k) out += out[from + k];  // puede leer lo que acaba de escribir
    }
    return out;
}

}  // namespace ff
