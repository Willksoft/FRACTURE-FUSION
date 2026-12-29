#include "ff/files.h"
#include "ff/sound.h"

#include <miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace ff {
namespace {

/// Más allá de esto, un archivo dañado llenaría la memoria.
constexpr size_t kMaxSamples = size_t(48000) * 2 * 3600 * 3;

Sound readOgg(const std::string& bytes) {
    Sound s;
    short* samples = nullptr;
    const int frames = stb_vorbis_decode_memory(reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()), &s.channels, &s.rate, &samples);
    if (frames > 0 && s.channels > 0) {
        s.samples.resize(std::min(size_t(frames) * size_t(s.channels), kMaxSamples));
        for (size_t i = 0; i < s.samples.size(); ++i) s.samples[i] = float(samples[i]) / 32768.f;
    }
    std::free(samples);
    return s;
}

Sound readOther(const std::string& bytes) {
    Sound s;
    ma_decoder decoder;
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    if (ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder) != MA_SUCCESS) return s;
    s.channels = int(decoder.outputChannels);
    s.rate = int(decoder.outputSampleRate);
    for (constexpr size_t kPart = 1 << 15; s.samples.size() < kMaxSamples;) {
        const size_t at = s.samples.size();
        s.samples.resize(at + kPart * size_t(s.channels));
        ma_uint64 got = 0;
        const ma_result result = ma_decoder_read_pcm_frames(&decoder, s.samples.data() + at, kPart, &got);
        s.samples.resize(at + size_t(got) * size_t(s.channels));
        if (result != MA_SUCCESS || got == 0) break;
    }
    ma_decoder_uninit(&decoder);
    return s;
}

}  // namespace

Sound loadSound(const std::filesystem::path& path) {
    const std::string bytes = readFile(path);
    Sound s = bytes.starts_with("OggS") && bytes.size() < (size_t(1) << 31) ? readOgg(bytes) : readOther(bytes);
    if (s.samples.empty() || s.channels < 1 || s.rate < 1000 || s.rate > 768000)
        throw std::runtime_error("No se entiende el sonido de «" + toUtf8(path.filename()) + "». Tiene que ser WAV, MP3, FLAC u OGG (Vorbis)");
    for (float& v : s.samples) v = std::isfinite(v) ? std::clamp(v, -8.f, 8.f) : 0;
    return s;
}

void saveWav(const Sound& sound, const std::filesystem::path& path) {
    const uint64_t size = uint64_t(sound.samples.size()) * 2;
    if (size > 4'000'000'000u) throw std::runtime_error("El sonido no cabe en un archivo WAV: guárdalo por partes");
    std::string head;
    const auto put = [&](uint64_t value, int bytes) {
        for (int k = 0; k < bytes; ++k) head += char(uint8_t(value >> (8 * k)));
    };
    const auto channels = uint64_t(sound.channels), rate = uint64_t(sound.rate);
    head += "RIFF";
    put(36 + size, 4);
    head += "WAVEfmt ";
    put(16, 4);
    put(1, 2);
    put(channels, 2);
    put(rate, 4);
    put(rate * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    head += "data";
    put(size, 4);
    FileWriter file(path);
    file.write(head);
    std::string part;
    for (size_t i = 0; i < sound.samples.size();) {
        part.clear();
        for (const size_t end = std::min(i + (1 << 16), sound.samples.size()); i < end; ++i) {
            const auto v = int16_t(std::lround(std::clamp(sound.samples[i], -1.f, 1.f) * 32767.f));
            part += char(uint8_t(uint16_t(v)));
            part += char(uint8_t(uint16_t(v) >> 8));
        }
        file.write(part);
    }
    file.commit();
}

}  // namespace ff
