#include "ff/sequence.h"

#include "ff/files.h"
#include "ff/geometry.h"
#include "ff/mesh_io.h"
#include "ff/picture.h"
#include "formats/formats.h"
#include "video.h"

#include <optional>
#include <stdexcept>
#include <utility>

namespace ff {

struct SequenceWriter::Parts {
    std::filesystem::path path;
    std::string kind;
    int first, last, fps;
    std::optional<VideoWriter> video;
    std::unique_ptr<formats::UsdWriter> usd;
};

std::string extensionOf(const std::filesystem::path& path) {
    std::string e = toUtf8(path.extension());
    if (!e.empty()) e.erase(0, 1);
    for (char& c : e)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return e;
}

SequenceWriter::SequenceWriter(std::filesystem::path path, int first, int last, int fps) : parts_(new Parts{std::move(path), {}, first, last, fps, {}, {}}) {
    parts_->kind = extensionOf(parts_->path);
}
SequenceWriter::~SequenceWriter() = default;

bool SequenceWriter::oneFile() const { return parts_->kind == "avi" || parts_->kind == "usda"; }

std::filesystem::path SequenceWriter::file(int frame) const {
    return oneFile() || parts_->last <= parts_->first ? parts_->path : numberedFile(parts_->path, frame);
}

void SequenceWriter::add(const Geometry& result, int frame) {
    Parts& p = *parts_;
    if (p.kind == "avi") {
        if (!result.picture) throw std::runtime_error("En un vídeo solo se guardan imágenes: usa el render final o un nodo de imagen");
        add(result.picture->opaque(), frame);
    } else if (result.picture) savePicture(*result.picture, file(frame));
    else if (p.kind == "usda") {
        if (!p.usd) p.usd = std::make_unique<formats::UsdWriter>(p.path, p.first, p.last, p.fps);
        p.usd->add(result, frame);
    } else if (p.kind == "vdb" && p.last > p.first) writeFileSafely(file(frame), formats::writeVdb(result, true));  // al principio puede no haber humo
    else saveMesh(result, file(frame));
}

void SequenceWriter::add(const Image& image, int frame) {
    Parts& p = *parts_;
    if (p.kind == "avi") {
        if (!p.video) p.video.emplace(p.path, image.width, image.height, p.fps);
        p.video->add(image);
    } else if (p.kind == "png" || p.kind.empty()) savePng(image, file(frame));
    else savePicture(Picture(image), file(frame));
}

void SequenceWriter::finish() {
    if (parts_->video) parts_->video->finish();
    if (parts_->usd) parts_->usd->finish();
    parts_->video.reset();
    parts_->usd.reset();
}

void saveResult(const Geometry& result, const std::filesystem::path& path) {
    SequenceWriter writer(path, 1, 1, 24);
    writer.add(result, 1);
    writer.finish();
}

}  // namespace ff
