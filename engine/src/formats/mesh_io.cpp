#include "formats/alembic.h"
#include "formats/usd_read.h"

#include "ff/files.h"
#include "ff/sequence.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <tuple>
#include <unordered_map>

namespace ff {
namespace formats {
namespace {

/// Une los puntos que están prácticamente en el mismo lugar y descarta los que
/// no usa ninguna cara.
Geometry weld(const Geometry& g) {
    if (g.primCount() == 0) return g;
    const double tolerance = std::max(1e-6 * double(g.bounds().diagonal()), 1e-30);
    const Vec3d origin = g.bounds().min.cast<double>();
    using Cell = Eigen::Matrix<int64_t, 3, 1>;
    const auto hash = [](const Cell& c) {
        return uint64_t(c.x()) * 0x9e3779b97f4a7c15ull ^ uint64_t(c.y()) * 0xc2b2ae3d27d4eb4full ^
               uint64_t(c.z()) * 0x165667b19e3779f9ull;
    };
    // Celdas del doble de la tolerancia: dos puntos cercanos están en la misma o en una contigua.
    std::unordered_multimap<uint64_t, int32_t> grid;
    grid.reserve(g.pointCount());
    std::vector<int32_t> target(g.pointCount(), -1), kept;
    const auto& points = g.positions();
    const auto representative = [&](int32_t i) {
        if (target[size_t(i)] >= 0) return target[size_t(i)];
        const Vec3d local = (points[size_t(i)].cast<double>() - origin) / (2 * tolerance);
        const Cell cell(int64_t(std::floor(local.x())), int64_t(std::floor(local.y())), int64_t(std::floor(local.z())));
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const auto [first, last] = grid.equal_range(hash(cell + Cell(dx, dy, dz)));
                    for (auto it = first; it != last; ++it)
                        if ((points[size_t(kept[size_t(it->second)])] - points[size_t(i)]).cast<double>().norm() <= tolerance)
                            return target[size_t(i)] = it->second;
                }
        const auto index = int32_t(kept.size());
        kept.push_back(i);
        grid.emplace(hash(cell), index);
        return target[size_t(i)] = index;
    };

    std::vector<int32_t> starts{0}, vertices, face, source;
    for (size_t f = 0; f < g.primCount(); ++f) {
        face.clear();
        for (int32_t v : g.prim(f))
            if (const int32_t r = representative(v); face.empty() || face.back() != r) face.push_back(r);
        while (face.size() > 1 && face.front() == face.back()) face.pop_back();
        if (face.size() < 3) continue;  // la cara se ha reducido a una línea
        vertices.insert(vertices.end(), face.begin(), face.end());
        starts.push_back(int32_t(vertices.size()));
        source.push_back(int32_t(f));
    }
    Geometry out;
    out.points = g.points.gather(kept);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(source);
    return out;
}

}  // namespace

void warn(const ImportOptions& options, std::string text) {
    if (options.warnings) options.warnings->push_back(std::move(text));
}

void needs(const ImportOptions& options, const std::filesystem::path& file) {
    if (options.files) options.files->push_back(file);
}

Geometry assemble(Parts parts, const ImportOptions& options) {
    for (const Vec3& p : parts.positions)
        if (!(p.cwiseAbs().array() < 1e18f).all()) throw CookError("El archivo tiene coordenadas imposibles");
    const auto count = int64_t(parts.positions.size());
    if (count > std::numeric_limits<int32_t>::max()) throw CookError("El archivo tiene demasiados puntos");
    for (int32_t v : parts.vertices)
        if (v < 0 || v >= count) throw CookError("El archivo está dañado: una cara usa un punto que no existe");
    if ((!parts.pointColors.empty() && parts.pointColors.size() != parts.positions.size()) ||
        (!parts.uvs.empty() && parts.uvs.size() != parts.vertices.size()))
        throw CookError("El archivo está dañado: faltan colores o coordenadas de textura");
    if (options.zUp)
        for (Vec3& p : parts.positions) p = Vec3(p.x(), p.z(), -p.y());

    // El color por punto se promedia en cada cara: aquí el color es de la superficie.
    if (!parts.pointColors.empty() && parts.starts.size() > 1 && parts.materials.empty()) {
        for (size_t f = 0; f + 1 < parts.starts.size(); ++f) {
            Material m;
            m.color = Vec3::Zero();
            const auto first = size_t(parts.starts[f]), last = size_t(parts.starts[f + 1]);
            for (size_t k = first; k < last; ++k) m.color += parts.pointColors[size_t(parts.vertices[k])] / float(last - first);
            parts.materials.push_back(m);
            parts.material[f] = int32_t(f);
        }
    }
    const bool cloud = parts.starts.size() == 1;
    Geometry g = Geometry::fromPolygons(std::move(parts.positions), std::move(parts.starts), std::move(parts.vertices));
    if (cloud && !parts.pointColors.empty()) g.points.edit<Vec3>(attr::color) = std::move(parts.pointColors);
    if (!parts.materials.empty()) setMaterials(g, parts.materials, parts.material);
    if (std::any_of(parts.uvs.begin(), parts.uvs.end(), [](const Vec2& uv) { return uv.allFinite(); })) setCornerUvs(g, parts.uvs);
    if (parts.placement) {
        auto& source = g.points.edit<int32_t>("_source");
        for (size_t i = 0; i < source.size(); ++i) source[i] = int32_t(i);
        *parts.placement = {};
    }
    if (options.weld) g = weld(g);
    if (parts.placement) {
        parts.placement->source = *g.points.find<int32_t>("_source");
        g.points.remove("_source");
    }
    if (options.fit) {
        const Bounds b = g.bounds();
        const float largest = b.size().maxCoeff();
        const float scale = largest > 0 ? 2.0f / largest : 1.0f;
        const Vec3 center = b.center();
        // La posición original no cambia: la textura crece con el objeto.
        if (g.prims.has("texture")) keepRest(g);
        for (Vec3& p : g.editPositions()) p = (p - center) * scale;
        if (parts.placement) {
            parts.placement->center = center;
            parts.placement->scale = scale;
        }
    }
    return g;
}

Palette paletteOf(const Geometry& g) {
    Palette out;
    const Materials look(g);
    const auto* own = g.prims.find<int32_t>("material");
    using Key = std::tuple<float, float, float, float, float, float, float, int32_t, int32_t, int32_t, float, int32_t, float>;
    std::map<Key, int32_t> known;
    out.ofPrim.resize(g.primCount());
    for (size_t f = 0; f < g.primCount(); ++f) {
        out.own |= own && (*own)[f];
        const Material m = look.prim(f);
        const Key key(m.color.x(), m.color.y(), m.color.z(), m.roughness, m.metal, m.emission, m.glass, m.texture, m.roughTexture, m.bumpTexture, m.bump,
                      m.normalTexture, m.normalAmount);
        const auto [it, isNew] = known.try_emplace(key, int32_t(out.materials.size()));
        if (isNew) out.materials.push_back(m);
        out.ofPrim[f] = it->second;
    }
    return out;
}

std::filesystem::path ImageFiles::of(int32_t id) {
    const textures::Source source = textures::source(id);
    std::error_code error;
    if (!source.path.empty()) {
        const auto file = std::filesystem::relative(source.path, std::filesystem::absolute(path_).parent_path(), error);
        return error || file.empty() ? source.path : file;
    }
    if (const auto it = saved_.find(id); it != saved_.end()) return it->second;
    const std::string ending = source.bytes.starts_with("\xff\xd8") ? ".jpg" : ".png";
    for (size_t k = saved_.size() + 1;; ++k) {
        auto file = path_;
        file.replace_extension();
        file += "_textura" + std::to_string(k) + ending;
        if (std::any_of(saved_.begin(), saved_.end(), [&](const auto& s) { return s.second == file.filename(); })) continue;
        if (std::filesystem::exists(file, error)) {
            if (std::filesystem::file_size(file, error) != source.bytes.size() || readFile(file) != source.bytes) continue;
        } else writeFileSafely(file, source.bytes);
        return saved_[id] = file.filename();
    }
}

std::string_view Words::next() {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!text_.empty() && blank(text_.front())) text_.remove_prefix(1);
    size_t n = 0;
    while (n < text_.size() && !blank(text_[n])) ++n;
    const auto word = text_.substr(0, n);
    text_.remove_prefix(n);
    return word;
}

double Words::number() {
    std::string_view word = next();
    if (!word.empty() && word.front() == '+') word.remove_prefix(1);
    double value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (word.empty() || error == std::errc::invalid_argument || end != word.data() + word.size())
        throw CookError(word.empty() ? "El archivo está cortado" : "«" + std::string(word.substr(0, 40)) + "» no es un número");
    return value;
}

}  // namespace formats

Geometry loadMesh(const std::filesystem::path& path, const ImportOptions& options) {
    const std::string kind = extensionOf(path);
    try {
        formats::needs(options, path);
        const std::string bytes = readFile(path);
        if (kind == "stl") return formats::assemble(formats::readStl(bytes), options);
        if (kind == "ply") return formats::assemble(formats::readPly(bytes), options);
        if (kind == "glb" || kind == "gltf") return formats::assemble(formats::readGltf(bytes, path, options), options);
        if (kind == "fbx") return formats::assemble(formats::readFbx(bytes, path, options), options);
        if (kind.starts_with("usd")) return formats::assemble(formats::readUsd(bytes, path, options), options);
        // Sin extensión, o con una de copia como «.bak», se prueba como OBJ.
        if (kind == "obj" || kind.empty()) return formats::assemble(formats::readObj(bytes, path.parent_path(), options), options);
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
    if (kind == "abc") throw CookError("Los archivos de Alembic se leen con el nodo «Importar Alembic»");
    throw CookError("No se pueden abrir archivos «." + kind + "». Sirven OBJ, STL, PLY, GLB, GLTF, FBX y USD");
}

void saveMesh(const Geometry& g, const std::filesystem::path& path) {
    const std::string kind = extensionOf(path);
    try {
        if (kind == "obj" || kind.empty()) return formats::writeObj(g, path);
        if (kind == "stl") return writeFileSafely(path, formats::writeStl(g));
        if (kind == "ply") return writeFileSafely(path, formats::writePly(g));
        if (kind == "glb") return writeFileSafely(path, formats::writeGlb(g));
        if (kind == "vdb") return writeFileSafely(path, formats::writeVdb(g));
        if (kind == "usda") {
            formats::UsdWriter writer(path, 1, 1, 24);
            writer.add(g, 1);
            return writer.finish();
        }
        if (kind == "abc") {
            formats::AbcWriter writer(path, 1, 24);
            writer.add(g);
            return writer.finish();
        }
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
    throw CookError("No se puede guardar en «." + kind + "». Sirven OBJ, STL, PLY, GLB, USDA y ABC, y VDB para el humo");
}

}  // namespace ff
