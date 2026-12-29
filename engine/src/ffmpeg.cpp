#include "ffmpeg.h"

#include "ff/files.h"
#include "hash.h"
#include "nodes/nodes.h"
#include "script/process.h"

#include <chrono>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <vector>

namespace ff {
namespace {

std::filesystem::path program() {
    const auto found = script::findPrograms("ffmpeg");
    return found.empty() ? std::filesystem::path() : found.front();
}

/// Ruta que ffmpeg no puede confundir con una opción ni con una dirección de internet.
std::string plain(const std::filesystem::path& path) { return "file:" + toUtf8(std::filesystem::absolute(path)); }

/// Falso si no termina bien.
bool run(const std::vector<std::string>& arguments, std::stop_token stop) {
    std::vector<std::string> all{"-hide_banner", "-nostdin", "-loglevel", "quiet", "-progress", "pipe:1", "-y"};
    all.insert(all.end(), arguments.begin(), arguments.end());
    const auto process = script::Process::start(program(), all);
    if (!process) return false;
    const std::stop_callback onStop(stop, [&] { process->kill(); });
    // Va contando cómo avanza; al acabar escribe «progress=end».
    std::string line;
    bool finished = false;
    for (char c; process->read(&c, 1);) {
        if (c != '\n') {
            line += c;
            continue;
        }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        finished = line == "progress=end";
        line.clear();
    }
    return finished && !stop.stop_requested();
}

/// Archivo a medio hacer: se borra si no se llega a guardar.
struct Unfinished {
    std::filesystem::path path;
    ~Unfinished() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
    void moveTo(const std::filesystem::path& place) const {
        std::error_code error;
        std::filesystem::rename(path, place, error);
        if (error) throw std::runtime_error("No se puede escribir en " + toUtf8(place));
    }
    bool empty() const {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        return error || size == 0;
    }
};

/// Quita las copias de vídeos que no se usan desde hace un mes.
void forgetOld(const std::filesystem::path& folder) {
    const auto limit = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 30);
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (it->path().extension() == ".avi" && it->last_write_time(ignored) < limit && !ignored) std::filesystem::remove(it->path(), ignored);
    }
}

}  // namespace

bool isVideo(std::string_view e) { return e == "avi" || e == "mp4" || e == "mov" || e == "m4v" || e == "mkv" || e == "webm"; }

bool ffmpegFound() { return !program().empty(); }

std::filesystem::path playableVideo(const std::filesystem::path& path, std::stop_token stop) {
    std::string extension = toUtf8(path.extension());
    for (char& c : extension)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    if (extension == ".avi") return path;
    if (!std::filesystem::exists(path)) throw std::runtime_error("No se encuentra el archivo " + toUtf8(path));
    Hasher h;
    h.add(toUtf8(std::filesystem::absolute(path)));
    h.add(nodes::stampOf(path));
    static std::mutex one;
    const std::lock_guard lock(one);  // si dos nodos piden el mismo, el segundo espera al primero
    const auto folder = std::filesystem::temp_directory_path() / "fracture-fusion-videos";
    const auto ready = folder / (std::to_string(h.value()) + ".avi");
    std::error_code error;
    if (std::filesystem::exists(ready, error)) {
        std::filesystem::last_write_time(ready, std::filesystem::file_time_type::clock::now(), error);
        return ready;
    }
    if (!ffmpegFound()) throw std::runtime_error("Para leer este vídeo hace falta el programa ffmpeg, que es gratuito (ffmpeg.org). Instálalo o convierte el vídeo a AVI o a imágenes numeradas");
    std::filesystem::create_directories(folder, error);
    if (error) throw std::runtime_error("No se puede escribir en " + toUtf8(folder));
    forgetOld(folder);
    const Unfinished part{folder / (std::to_string(h.value()) + ".parte")};
    // Con más tamaño, un vídeo largo no cabría en un AVI.
    const bool done = run({"-protocol_whitelist", "file", "-i", plain(path), "-map", "0:v:0", "-an", "-vf",
                           "scale=w='min(1920,iw)':h='min(1920,ih)':force_original_aspect_ratio=decrease:out_range=full", "-c:v", "mjpeg", "-q:v", "2", "-pix_fmt", "yuvj420p",
                           "-fs", "1900000000", "-f", "avi", plain(part.path)}, stop);
    if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido la lectura del vídeo");
    if (!done || part.empty()) throw std::runtime_error("ffmpeg no ha podido leer el vídeo " + toUtf8(path.filename()));
    part.moveTo(ready);
    return ready;
}

void saveMp4(const std::filesystem::path& avi, const std::filesystem::path& mp4) {
    auto name = mp4;
    name += ".parte";
    const Unfinished part{name};
    // No todas las versiones de ffmpeg traen los mismos codificadores.
    for (const auto& codec : {std::vector<std::string>{"libx264", "-crf", "17", "-preset", "medium"}, {"libopenh264", "-b:v", "12M"},
                              {"h264_mf", "-b:v", "12M"}, {"mpeg4", "-q:v", "2"}}) {
        std::vector<std::string> arguments{"-protocol_whitelist", "file", "-i", plain(avi), "-vf", "scale=trunc((iw+1)/2)*2:trunc((ih+1)/2)*2:out_range=tv", "-c:v"};
        arguments.insert(arguments.end(), codec.begin(), codec.end());
        for (const char* a : {"-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "192k", "-movflags", "+faststart", "-f", "mp4"}) arguments.emplace_back(a);
        arguments.push_back(plain(part.path));
        if (run(arguments, {}) && !part.empty()) return part.moveTo(mp4);
    }
    throw std::runtime_error("ffmpeg no ha podido guardar " + toUtf8(mp4));
}

}  // namespace ff
