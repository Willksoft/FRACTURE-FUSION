#include "video.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <optional>
#include <stdexcept>

namespace ff {
namespace {

/// Más allá, muchos programas ya no abren un AVI.
constexpr uint64_t kMaxSize = 2'000'000'000;

void put32(std::string& out, uint32_t v) {
    for (int k = 0; k < 4; ++k) out += char(uint8_t(v >> (8 * k)));
}
void put16(std::string& out, uint32_t v) {
    for (int k = 0; k < 2; ++k) out += char(uint8_t(v >> (8 * k)));
}
uint32_t get32(const char* p) {
    uint32_t v = 0;
    for (int k = 0; k < 4; ++k) v |= uint32_t(uint8_t(p[k])) << (8 * k);
    return v;
}

class VideoReader {
public:
    explicit VideoReader(const std::filesystem::path& path) : name_(toUtf8(path)) {
        std::error_code error;
        if (!std::filesystem::exists(path, error)) throw std::runtime_error("No existe el archivo «" + name_ + "»");
        size_ = std::filesystem::file_size(path, error);
        file_.open(path, std::ios::binary);
        if (error || !file_) throw std::runtime_error("No se puede leer «" + name_ + "»");
        char head[12];
        if (size_ < 12 || !read(0, head, 12) || std::memcmp(head, "RIFF", 4) || std::memcmp(head + 8, "AVI ", 4))
            throw std::runtime_error("«" + name_ + "» no es un vídeo AVI");
        // Los vídeos muy largos llevan varios bloques RIFF seguidos.
        walk(0, size_, 0);
        if (!stream_) throw std::runtime_error("«" + name_ + "» no tiene imágenes");
        if (codec_ != "MJPG")
            throw std::runtime_error("«" + name_ + "» no es Motion JPEG. Se puede convertir con ffmpeg: ffmpeg -i original.mp4 -c:v mjpeg -q:v 2 nuevo.avi");
        if (frames_.empty()) throw std::runtime_error("«" + name_ + "» no tiene ningún fotograma");
    }

    VideoFrame frame(int index) {
        size_t i = std::min(size_t(std::max(index, 0)), frames_.size() - 1);
        // Un fotograma vacío repite el anterior.
        while (i > 0 && frames_[i].size == 0) --i;
        std::string bytes(frames_[i].size, '\0');
        if (!read(frames_[i].offset, bytes.data(), bytes.size())) throw std::runtime_error("«" + name_ + "» está cortado o dañado");
        return {decodeImage(bytes, name_), int(frames_.size()), fps_};
    }

private:
    struct Chunk {
        uint64_t offset;
        uint32_t size;
    };

    bool read(uint64_t offset, char* to, size_t count) {
        if (offset > size_ || count > size_ - offset) return false;
        file_.clear();
        file_.seekg(std::streamoff(offset));
        file_.read(to, std::streamsize(count));
        return bool(file_);
    }

    void walk(uint64_t at, uint64_t end, int depth) {
        char head[12];
        while (end - at >= 8 && read(at, head, 8)) {
            const std::string_view id(head, 4);
            const uint32_t size = get32(head + 4);
            const uint64_t body = at + 8, stop = std::min<uint64_t>(body + size, end);
            if (id == "RIFF" || id == "LIST") {
                if (depth < 6 && stop - body >= 4) walk(body + 4, stop, depth + 1);
            } else if (id == "strh") {
                char kind[4];
                const bool video = size >= 4 && read(body, kind, 4) && !std::memcmp(kind, "vids", 4);
                if (video && !stream_) {
                    stream_ = streams_, reading_ = true;
                    char rate[8];
                    if (size >= 28 && read(body + 20, rate, 8) && get32(rate) > 0) fps_ = double(get32(rate + 4)) / get32(rate);
                }
                else reading_ = false;
                ++streams_;
            } else if (id == "strf" && reading_) {
                char name[4];
                if (size >= 20 && read(body + 16, name, 4)) codec_.assign(name, 4);
                for (char& c : codec_)
                    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
                reading_ = false;
            } else if (stream_ && (id.substr(2) == "dc" || id.substr(2) == "db") && (id[0] - '0') * 10 + (id[1] - '0') == *stream_) {
                if (body + size <= size_) frames_.push_back({body, size});
            }
            // Los trozos empiezan siempre en un número par.
            const uint64_t next = body + size + (size & 1);
            if (next >= end) return;
            at = next;
        }
    }

    std::string name_, codec_;
    std::ifstream file_;
    uint64_t size_ = 0;
    std::vector<Chunk> frames_;
    std::optional<int> stream_;
    int streams_ = 0;
    double fps_ = 0;
    bool reading_ = false;
};

}  // namespace

VideoWriter::VideoWriter(const std::filesystem::path& path, int width, int height, int fps, Sound sound)
    : file_(path), width_(width), height_(height), fps_(std::max(fps, 1)), sound_(std::move(sound)) {
    file_.write(header());
}

std::string VideoWriter::header() const {
    const bool heard = !sound_.samples.empty();
    const uint64_t index = 8 + uint64_t(chunks_.size()) * 16, total = file_.size() + index;
    std::string h = "RIFF";
    put32(h, uint32_t(total > 8 ? total - 8 : 0));
    h += "AVI LIST";
    put32(h, headerSize() - 32);
    h += "hdrlavih";
    put32(h, 56);
    for (uint32_t v : {uint32_t(1'000'000 / fps_), largest_ * uint32_t(fps_), 0u, heard ? 0x110u : 0x10u, frames_, 0u, heard ? 2u : 1u, largest_, uint32_t(width_), uint32_t(height_), 0u, 0u, 0u, 0u}) put32(h, v);
    h += "LIST";
    put32(h, 116);
    h += "strlstrh";
    put32(h, 56);
    h += "vidsMJPG";
    for (uint32_t v : {0u, 0u, 0u, 1u, uint32_t(fps_), 0u, frames_, largest_, 0xffffffffu, 0u}) put32(h, v);
    for (uint32_t v : {0u, 0u, uint32_t(width_), uint32_t(height_)}) put16(h, v);
    h += "strf";
    put32(h, 40);
    put32(h, 40);
    put32(h, uint32_t(width_));
    put32(h, uint32_t(height_));
    put16(h, 1);
    put16(h, 24);
    h += "MJPG";
    for (uint32_t v : {uint32_t(width_) * uint32_t(height_) * 3, 0u, 0u, 0u, 0u}) put32(h, v);
    if (heard) {
        const auto channels = uint32_t(sound_.channels), rate = uint32_t(sound_.rate), block = channels * 2;
        h += "LIST";
        put32(h, 92);
        h += "strlstrh";
        put32(h, 56);
        h += "auds";
        for (uint32_t v : {0u, 0u, 0u, 0u, block, rate * block, 0u, uint32_t(heard_), rate * block / uint32_t(fps_) + block, 0xffffffffu, block, 0u, 0u}) put32(h, v);
        h += "strf";
        put32(h, 16);
        put16(h, 1);
        put16(h, channels);
        put32(h, rate);
        put32(h, rate * block);
        put16(h, block);
        put16(h, 16);
    }
    h += "LIST";
    put32(h, uint32_t(file_.size() > headerSize() ? file_.size() - headerSize() + 4 : 4));
    h += "movi";
    return h;
}

void VideoWriter::add(const Image& image) {
    if (image.width != width_ || image.height != height_) throw std::runtime_error("Todas las imágenes de un vídeo deben tener el mismo tamaño");
    // Hasta 90, el color va a la mitad de tamaño, que es lo que entienden todos los reproductores.
    std::string bytes = encodeJpg(image, 90);
    ++frames_;
    largest_ = std::max(largest_, uint32_t(bytes.size()));
    chunk("00dc", bytes);
    if (sound_.samples.empty()) return;
    // Detrás de cada imagen, lo que suena mientras se ve. Si el sonido es más corto, silencio.
    const auto until = size_t(uint64_t(frames_) * uint64_t(sound_.rate) / uint64_t(fps_));
    bytes.clear();
    for (size_t i = heard_ * size_t(sound_.channels); i < until * size_t(sound_.channels); ++i)
        put16(bytes, uint32_t(uint16_t(i < sound_.samples.size() ? int16_t(std::lround(std::clamp(sound_.samples[i], -1.f, 1.f) * 32767.f)) : int16_t(0))));
    heard_ = until;
    chunk("01wb", bytes);
}

void VideoWriter::chunk(const char* id, const std::string& bytes) {
    if (file_.size() + bytes.size() + 16 * (chunks_.size() + 2) > kMaxSize)
        throw std::runtime_error("El vídeo pasa de 2 GB: guárdalo por partes o como imágenes");
    const auto size = uint32_t(bytes.size());
    chunks_.push_back({id, uint32_t(file_.size() - headerSize() + 4), size});
    std::string out = id;
    put32(out, size);
    out += bytes;
    if (size & 1) out += '\0';
    file_.write(out);
}

void VideoWriter::finish() {
    const std::string head = header();
    std::string index = "idx1";
    put32(index, uint32_t(chunks_.size() * 16));
    for (const Entry& f : chunks_) {
        index += f.id;
        put32(index, 0x10);
        put32(index, f.offset);
        put32(index, f.size);
    }
    file_.write(index);
    file_.patch(0, head);
    file_.commit();
}

VideoFrame readVideoFrame(const std::filesystem::path& path, int index) { return VideoReader(path).frame(index); }

}  // namespace ff
