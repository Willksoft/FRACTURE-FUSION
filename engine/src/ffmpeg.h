// Los vídeos MP4, MOV y parecidos se leen y se guardan con el programa ffmpeg,
// si está instalado. Aquí dentro todo se maneja en AVI.
#pragma once

#include <filesystem>
#include <stop_token>
#include <string_view>

namespace ff {

/// Cierto si la extensión, en minúsculas y sin punto, es de un vídeo.
bool isVideo(std::string_view extension);

bool ffmpegFound();

/// El mismo vídeo en un AVI que sabe leer readVideoFrame(). La primera vez se
/// convierte a un archivo temporal, que se aprovecha después. Lanza
/// std::runtime_error, también si se interrumpe.
std::filesystem::path playableVideo(const std::filesystem::path& path, std::stop_token stop = {});

/// Convierte un AVI en MP4, con su sonido. Lanza std::runtime_error.
void saveMp4(const std::filesystem::path& avi, const std::filesystem::path& mp4);

}  // namespace ff
