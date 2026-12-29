#include "ff/sequence.h"

#include "ff/files.h"
#include "ff/geometry.h"
#include "ff/mesh_io.h"
#include "ff/picture.h"
#include "ffmpeg.h"
#include "formats/alembic.h"
#include "video.h"

#include <optional>
#include <stdexcept>
#include <utility>

namespace ff {

struct SequenceWriter::Parts {
    std::filesystem::path path;
    std::string kind;
    int first, last, fps;
    Sound sound;
    std::filesystem::path scratch;  ///< AVI del que saldrá el MP4.
    std::optional<VideoWriter> video;
    std::unique_ptr<formats::UsdWriter> usd;
    std::unique_ptr<formats::AbcWriter> abc;
};

std::string extensionOf(const std::filesystem::path& path) {
    std::string e = toUtf8(path.extension());
    if (!e.empty()) e.erase(0, 1);
    for (char& c : e)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return e;
}

SequenceWriter::SequenceWriter(std::filesystem::path path, int first, int last, int fps) : parts_(new Parts{std::move(path), {}, first, last, fps, {}, {}, {}, {}, {}}) {
    parts_->kind = extensionOf(parts_->path);
    if (parts_->kind != "mp4") return;
    // Mejor saberlo antes de calcular la animación.
    if (!ffmpegFound()) throw std::runtime_error("Para guardar en MP4 hace falta el programa ffmpeg, que es gratuito (ffmpeg.org). Sin él puedes guardar en AVI");
    parts_->scratch = parts_->path;
    parts_->scratch += ".parte.avi";
}
SequenceWriter::~SequenceWriter() {
    parts_->video.reset();
    std::error_code ignored;
    if (!parts_->scratch.empty()) std::filesystem::remove(parts_->scratch, ignored);
}

bool SequenceWriter::oneFile() const { return parts_->kind == "avi" || parts_->kind == "mp4" || parts_->kind == "usda" || parts_->kind == "abc"; }

std::filesystem::path SequenceWriter::file(int frame) const {
    return oneFile() || parts_->last <= parts_->first ? parts_->path : numberedFile(parts_->path, frame);
}

void SequenceWriter::sound(Sound sound) {
    if (parts_->video) throw std::logic_error("El sonido se da antes que las imágenes");
    parts_->sound = std::move(sound);
}

void SequenceWriter::add(const Geometry& result, int frame) {
    Parts& p = *parts_;
    if (p.kind == "avi" || p.kind == "mp4") {
        if (!result.picture) throw std::runtime_error("En un vídeo solo se guardan imágenes: usa el render final o un nodo de imagen");
        add(result.picture->opaque(), frame);
    } else if (result.picture) savePicture(*result.picture, file(frame));
    else if (p.kind == "usda") {
        if (!p.usd) p.usd = std::make_unique<formats::UsdWriter>(p.path, p.first, p.last, p.fps);
        p.usd->add(result, frame);
    } else if (p.kind == "abc") {
        if (!p.abc) p.abc = std::make_unique<formats::AbcWriter>(p.path, p.first, p.fps);
        p.abc->add(result);
    } else if (p.kind == "vdb" && p.last > p.first) writeFileSafely(file(frame), formats::writeVdb(result, true));  // al principio puede no haber humo
    else saveMesh(result, file(frame));
}

void SequenceWriter::add(const Image& image, int frame) {
    Parts& p = *parts_;
    if (p.kind == "avi" || p.kind == "mp4") {
        if (!p.video) p.video.emplace(p.kind == "mp4" ? p.scratch : p.path, image.width, image.height, p.fps, std::move(p.sound));
        p.video->add(image);
    } else if (p.kind == "png" || p.kind.empty()) savePng(image, file(frame));
    else savePicture(Picture(image), file(frame));
}

void SequenceWriter::finish() {
    if (parts_->video) parts_->video->finish();
    if (parts_->usd) parts_->usd->finish();
    if (parts_->abc) parts_->abc->finish();
    parts_->video.reset();
    parts_->usd.reset();
    parts_->abc.reset();
    if (parts_->kind != "mp4") return;
    saveMp4(parts_->scratch, parts_->path);
    std::error_code ignored;
    std::filesystem::remove(parts_->scratch, ignored);
}

void saveResult(const Geometry& result, const std::filesystem::path& path) {
    SequenceWriter writer(path, 1, 1, 24);
    writer.add(result, 1);
    writer.finish();
}

}  // namespace ff
