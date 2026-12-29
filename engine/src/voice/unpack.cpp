#include "voice/unpack.h"

#include <miniz.h>

#include <cstdint>
#include <stdexcept>

namespace ff::voice {
namespace {

[[noreturn]] void broken() { throw std::runtime_error("El archivo descargado está dañado"); }

std::string gunzip(const std::string& z) {
    size_t at = 10;
    if (z.size() < 18) broken();
    const auto flags = uint8_t(z[3]);
    if (flags & 4) at += 2 + uint8_t(z[at]) + size_t(uint8_t(z[at + 1])) * 256;
    for (int bit : {8, 16})  // nombre y comentario, terminados en cero
        if (flags & bit) {
            at = z.find('\0', at);
            if (at == std::string::npos) broken();
            ++at;
        }
    if (flags & 2) at += 2;
    if (at >= z.size()) broken();
    // Lo que ocupa abierto va en los cuatro últimos bytes.
    size_t size = 0;
    for (size_t k = 4; k > 0; --k) size = size << 8 | uint8_t(z[z.size() - 5 + k]);
    if (size > (size_t(1) << 30)) broken();
    std::string out(size, '\0');
    if (tinfl_decompress_mem_to_mem(out.data(), size, z.data() + at, z.size() - at, 0) != size) broken();
    return out;
}

}  // namespace

std::string unpackOne(const std::string& archive, std::string_view ending) {
    if (archive.starts_with("PK")) {
        mz_zip_archive zip{};
        if (!mz_zip_reader_init_mem(&zip, archive.data(), archive.size(), 0)) broken();
        std::string out;
        bool found = false;
        for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip) && !found; ++i) {
            char name[512];
            mz_zip_reader_get_filename(&zip, i, name, sizeof name);
            if (!std::string_view(name).ends_with(ending)) continue;
            size_t size = 0;
            void* data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
            if (!data) break;
            out.assign(static_cast<const char*>(data), size);
            mz_free(data);
            found = true;
        }
        mz_zip_reader_end(&zip);
        if (!found) broken();
        return out;
    }
    if (!archive.starts_with("\x1f\x8b")) broken();
    const std::string tar = gunzip(archive);
    for (size_t at = 0; at + 512 <= tar.size() && tar[at] != '\0';) {
        const std::string name(tar.c_str() + at, std::min<size_t>(100, std::string_view(tar.c_str() + at).size()));
        const size_t size = std::stoull("0" + tar.substr(at + 124, 11), nullptr, 8);
        const char kind = tar[at + 156];
        if (size > tar.size() - at - 512) broken();
        if ((kind == '0' || kind == '\0') && name.ends_with(ending)) return tar.substr(at + 512, size);
        at += 512 + (size + 511) / 512 * 512;
    }
    broken();
}

}  // namespace ff::voice
