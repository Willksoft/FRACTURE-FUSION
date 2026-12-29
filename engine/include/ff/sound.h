#pragma once

#include "ff/graph.h"

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace ff {

/// Sonido en memoria. Las muestras de los canales van intercaladas, de -1 a 1.
struct Sound {
    int rate = 48000, channels = 1;
    std::vector<float> samples;
    size_t frames() const { return samples.size() / size_t(channels); }
    double seconds() const { return double(frames()) / rate; }
};

/// Lee WAV, MP3, FLAC u OGG. Lanza std::runtime_error.
Sound loadSound(const std::filesystem::path& path);
/// El mismo sonido con otra frecuencia de muestreo.
Sound resampled(const Sound& sound, int rate);
/// WAV de 16 bits. Lanza std::runtime_error.
void saveWav(const Sound& sound, const std::filesystem::path& path);

/// Todo lo que suena hasta el nodo, con los tiempos de quien lo mira.
std::vector<SoundCue> soundtrack(const Graph& graph, NodeId target, const std::filesystem::path& baseDir, std::stop_token stop = {});

/// Lo que suena en un tramo, con los tiempos contados desde su principio.
std::vector<SoundCue> between(const std::vector<SoundCue>& cues, double from, double to);

/// Mezcla en estéreo a 48 000 Hz, sin que se sature. Lo que no tiene archivo, como una
/// voz sin instalar, no suena. Lanza std::runtime_error si falta un archivo o no se entiende.
Sound mix(const std::vector<SoundCue>& cues, double seconds, std::stop_token stop = {});

/// Subtítulos en formato SRT con lo que se dice.
std::string subtitles(const std::vector<SoundCue>& cues, double seconds);

}  // namespace ff
