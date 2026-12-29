#include "people/library.h"

#include "ff/files.h"
#include "program_folder.h"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <cstring>
#include <stdexcept>

namespace ff::people {
namespace {

constexpr float kDecimetre = 0.1f;  // la unidad de MakeHuman

[[noreturn]] void damaged() {
    throw std::runtime_error("El archivo «personas/datos.ffper» está dañado. Vuelve a instalar el programa");
}

}  // namespace

Library::Library(const std::filesystem::path& folder) : folder_(folder) {
    std::string file = readFile(folder / "datos.ffper");
    if (!file.starts_with("FFPER1\n") || file.size() < 11) damaged();
    uint32_t size = 0;
    for (int i = 0; i < 4; ++i) size |= uint32_t(uint8_t(file[size_t(7 + i)])) << (8 * i);
    if (size > file.size() - 11) damaged();
    try {
        const auto head = nlohmann::json::parse(file.begin() + 11, file.begin() + 11 + std::ptrdiff_t(size));
        data_ = file.substr(11 + size);
        for (const auto& [name, b] : head.at("blobs").items()) {
            const std::string kind = b.at("kind");
            const Blob made{b.at("at").get<size_t>(), b.at("size").get<size_t>(), b.at("rows").get<size_t>(), b.at("columns").get<size_t>(),
                            kind == "u8" ? 1 : 2, kind == "i16", b.at("scale").get<float>()};
            if (made.at > data_.size() || made.size > data_.size() - made.at || made.rows > 1000000 || made.columns > 4) damaged();
            blobs_.emplace(name, made);
        }
        for (const auto& b : head.at("bones")) 
            bones.push_back({b.at("name").get<std::string>(), b.at("parent").get<int>(), b.at("head").get<std::vector<int32_t>>(), b.at("tail").get<std::vector<int32_t>>()});
        for (const auto& [name, unit] : head.at("faceUnits").items())
            for (const auto& [boneName, v] : unit.items())
                faceUnits[name].emplace_back(bone(boneName), Vec3(v.at(0).get<float>(), v.at(1).get<float>(), v.at(2).get<float>()));
        traits = head.at("traits").get<std::vector<std::string>>();
        heads = head.at("heads").get<std::vector<std::string>>();
        asymmetry = head.at("asymmetry").get<std::vector<std::string>>();
        bodyPoints = head.at("bodyPoints").get<size_t>();
        for (const auto& [name, v] : head.at("skins").items()) skins[name] = Vec3(v.at(0).get<float>(), v.at(1).get<float>(), v.at(2).get<float>());
        for (const auto& [name, p] : head.at("parts").items()) {
            Loose& l = loose_[name];
            for (size_t i = 0; i < 3; ++i) {
                const auto& s = p.at("scale").at(i);
                l.scale[i] = {s.at(0).get<int32_t>(), s.at(1).get<int32_t>(), s.at(2).get<float>() * kDecimetre};
            }
            l.image = p.value("image", "");
            l.normal = p.value("normal", false);
        }
    } catch (const nlohmann::json::exception&) {
        damaged();
    }
    base = vectors("base", kDecimetre);
    body = faces("body");
    weights = weightsOf("base");
    if (bodyPoints > base.size() || weights.starts.size() != base.size() + 1) damaged();
    const auto inside = [&](const std::vector<int32_t>& v, size_t count) {
        for (int32_t i : v)
            if (i < 0 || size_t(i) >= count) damaged();
    };
    inside(body.corners, bodyPoints);
    for (size_t i = 0; i < bones.size(); ++i) {
        inside(bones[i].head, base.size());
        inside(bones[i].tail, base.size());
        if (bones[i].head.empty() || bones[i].tail.empty() || bones[i].parent >= int(i)) damaged();
    }
}

const Library& Library::shared() {
    static const Library library([] {
        auto folder = findDataFolder("personas", "datos.ffper");
        if (folder.empty()) throw std::runtime_error("Falta la carpeta «personas», que tiene que estar junto al programa");
        return folder;
    }());
    return library;
}

int Library::bone(std::string_view name) const {
    for (size_t i = 0; i < bones.size(); ++i)
        if (bones[i].name == name) return int(i);
    damaged();
}

const Library::Blob& Library::blob(const std::string& name) const {
    const auto it = blobs_.find(name);
    if (it == blobs_.end()) damaged();
    return it->second;
}

/// Los valores enteros, fila a fila. En el archivo van columna a columna y cada
/// uno como diferencia con el anterior.
std::vector<int32_t> Library::whole(const std::string& name) const {
    const Blob& b = blob(name);
    const size_t count = b.rows * b.columns;
    std::vector<uint8_t> raw(count * size_t(b.bytes));
    if (count && stbi_zlib_decode_buffer(reinterpret_cast<char*>(raw.data()), int(raw.size()), data_.data() + b.at, int(b.size)) != int(raw.size())) damaged();
    std::vector<int32_t> out(count);
    for (size_t c = 0; c < b.columns; ++c) {
        uint16_t sum = 0;
        for (size_t r = 0; r < b.rows; ++r) {
            const size_t k = c * b.rows + r;
            if (b.bytes == 1) {
                out[r * b.columns + c] = raw[k];
                continue;
            }
            sum = uint16_t(sum + raw[k] + (raw[count + k] << 8));
            out[r * b.columns + c] = b.isSigned ? int32_t(int16_t(sum)) : int32_t(sum);
        }
    }
    return out;
}

std::vector<Vec3> Library::vectors(const std::string& name, float unit) const {
    const Blob& b = blob(name);
    if (b.columns != 3) damaged();
    const auto values = whole(name);
    std::vector<Vec3> out(b.rows);
    const float k = b.scale * unit;
    for (size_t i = 0; i < out.size(); ++i) out[i] = Vec3(float(values[3 * i]), float(values[3 * i + 1]), float(values[3 * i + 2])) * k;
    return out;
}

Faces Library::faces(const std::string& name) const {
    Faces f;
    for (int32_t n : whole(name + ".sides")) f.starts.push_back(f.starts.back() + n);
    f.corners = whole(name + ".corners");
    const auto uv = whole(name + ".uv");
    if (size_t(f.starts.back()) != f.corners.size() || uv.size() != f.corners.size() * 2) damaged();
    f.uvs.resize(f.corners.size());
    for (size_t i = 0; i < f.uvs.size(); ++i) f.uvs[i] = Vec2(float(uv[2 * i]), float(uv[2 * i + 1])) / 65535.f;
    return f;
}

Weights Library::weightsOf(const std::string& name) const {
    Weights w;
    for (int32_t n : whole(name + ".bones_n")) w.starts.push_back(w.starts.back() + n);
    for (int32_t b : whole(name + ".bones")) {
        if (size_t(b) >= bones.size()) damaged();
        w.bones.push_back(uint8_t(b));
    }
    for (int32_t a : whole(name + ".bones_w")) w.amounts.push_back(float(a) / 65535.f);
    if (size_t(w.starts.back()) != w.bones.size() || w.bones.size() != w.amounts.size()) damaged();
    return w;
}

std::shared_ptr<const Shape> Library::shape(const std::string& name) const {
    const std::lock_guard lock(mutex_);
    auto& kept = shapes_[name];
    if (kept) return kept;
    auto made = std::make_shared<Shape>();
    made->move = vectors("shape/" + name, kDecimetre);
    if (blobs_.contains("shape/" + name + ".at")) made->at = whole("shape/" + name + ".at");
    if (made->move.size() != (made->at.empty() ? base.size() : made->at.size())) damaged();
    for (int32_t i : made->at)
        if (size_t(i) >= base.size()) damaged();
    return kept = std::move(made);
}

std::shared_ptr<const Part> Library::part(const std::string& name) const {
    const std::lock_guard lock(mutex_);
    auto& kept = parts_[name];
    if (kept) return kept;
    const auto loose = loose_.find(name);
    if (loose == loose_.end()) damaged();
    auto made = std::make_shared<Part>();
    const auto refs = whole(name + ".refs");
    for (size_t i = 0; i + 2 < refs.size(); i += 3) made->refs.push_back({refs[i], refs[i + 1], refs[i + 2]});
    made->blend = vectors(name + ".blend", 1);
    made->offset = vectors(name + ".offset", kDecimetre);
    made->scale = loose->second.scale;
    made->image = loose->second.image;
    made->normal = loose->second.normal;
    made->faces = faces(name);
    if (blobs_.contains(name + ".group"))
        for (int32_t g : whole(name + ".group")) made->group.push_back(uint8_t(g));
    made->weights = weightsOf(name);
    if (blobs_.contains(name + ".hides")) made->hides = whole(name + ".hides");
    const size_t count = made->refs.size();
    if (made->blend.size() != count || made->offset.size() != count || made->weights.starts.size() != count + 1) damaged();
    if (!made->group.empty() && made->group.size() + 1 != made->faces.starts.size()) damaged();
    for (const auto& r : made->refs)
        for (int32_t i : r)
            if (size_t(i) >= base.size()) damaged();
    for (int32_t i : made->faces.corners)
        if (size_t(i) >= count) damaged();
    return kept = std::move(made);
}

std::filesystem::path Library::image(const std::string& file) const { return folder_ / file; }

}  // namespace ff::people
