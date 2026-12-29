// Guardar Alembic (Ogawa). Los datos van al disco según llegan; al terminar se
// escribe el árbol que dice dónde está cada uno.
#include "ff/files.h"
#include "ff/image.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"
#include "formats/alembic.h"
#include "hash.h"

#include <algorithm>
#include <stdexcept>

namespace ff::formats {
namespace {

constexpr uint64_t kIsData = uint64_t(1) << 63;
enum Pod { kChar = 2, kInt = 6, kUint64 = 7, kFloat = 10, kDouble = 11 };

/// Resumen de 16 letras: los programas lo usan para no leer dos veces lo mismo.
std::string digest(std::string_view bytes) {
    uint64_t a = 0x9e3779b97f4a7c15ull + bytes.size(), b = 0xc2b2ae3d27d4eb4full;
    for (size_t i = 0; i < bytes.size(); i += 8) {
        uint64_t word = 0;
        std::memcpy(&word, bytes.data() + i, std::min<size_t>(8, bytes.size() - i));
        a = mix64(a ^ word);
        b = mix64(b + word * 0x9e3779b97f4a7c15ull);
    }
    std::string out;
    put(out, a);
    put(out, b);
    return out;
}

/// Un valor en cada fotograma.
struct Channel {
    int pod = 0, extent = 1;
    bool array = false;
    std::string meta;
    std::vector<uint64_t> places;  ///< Dónde está el de cada fotograma.
    std::string last;              ///< Resumen del último, para no repetirlo.
};

struct Node {
    std::string meta;                         ///< Tipo de objeto.
    std::map<std::string, Channel> geom;      ///< Lo que va en «.geom», por su nombre.
    Channel visible{kChar, 1, false, {}, {}, {}};
    bool present = false;
};

std::string param(const char* scope, const char* meaning, int extent, const char* pod) {
    return std::string("arrayExtent=1;geoScope=") + scope + ";interpretation=" + meaning + ";isGeomParam=true;podExtent=" + std::to_string(extent) + ";podName=" + pod;
}

}  // namespace

struct AbcWriter::Impl {
    Impl(std::filesystem::path p, int from, int rate) : path(std::move(p)), first(from), fps(rate), out(path) {
        out.write(std::string_view("Ogawa\0\0\1\0\0\0\0\0\0\0\0", 16));
    }

    std::filesystem::path path;
    int first, fps;
    FileWriter out;
    size_t frames = 0;
    std::map<int32_t, Node> meshes;
    Node cloud;

    // --- Bloques

    uint64_t data(std::string_view bytes) {
        if (bytes.empty()) return kIsData;
        const uint64_t at = out.size();
        std::string size;
        put(size, uint64_t(bytes.size()));
        out.write(size);
        out.write(bytes);
        return at | kIsData;
    }
    uint64_t group(const std::vector<uint64_t>& parts) {
        if (parts.empty()) return 0;
        const uint64_t at = out.size();
        std::string all;
        put(all, uint64_t(parts.size()));
        for (uint64_t p : parts) put(all, p);
        out.write(all);
        return at;
    }

    template <class T>
    void set(Channel& c, const std::vector<T>& values) {
        const std::string_view bytes(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
        std::string key = digest(bytes);
        if (c.places.empty() || key != c.last) {
            c.places.push_back(data(key + std::string(bytes)));
            c.last = std::move(key);
        } else c.places.push_back(c.places.back());
    }

    // --- Un fotograma

    Channel& channel(Node& n, const std::string& name, Pod pod, int extent, bool array, std::string meta) {
        Channel& c = n.geom[name];
        if (c.places.empty()) c.pod = pod, c.extent = extent, c.array = array, c.meta = std::move(meta);
        return c;
    }
    template <class T>
    void store(Node& n, const std::string& name, Pod pod, int extent, std::string meta, const std::vector<T>& values, bool array = true) {
        Channel& c = channel(n, name, pod, extent, array, std::move(meta));
        const bool isNew = c.places.empty();
        set(c, values);
        // Lo que aparece más tarde tiene lo mismo desde el principio; hasta entonces no se ve.
        if (isNew) c.places.insert(c.places.begin(), frames, c.places.front());
    }
    void show(Node& n) {
        n.present = true;
        if (n.visible.places.empty() && frames) {
            set(n.visible, std::vector<int8_t>{0});
            n.visible.places.resize(frames, n.visible.places.front());
        }
        set(n.visible, std::vector<int8_t>{1});
    }
    void hide(Node& n) {
        if (n.visible.places.empty()) return;
        set(n.visible, std::vector<int8_t>{0});
        for (auto& [name, c] : n.geom) c.places.push_back(c.places.back());
    }
    void bounds(Node& n, const Bounds& b) {
        const Eigen::Vector3d low = b.min.cast<double>(), high = b.max.cast<double>();
        store(n, ".selfBnds", kDouble, 6, "interpretation=box", std::vector<double>{low.x(), low.y(), low.z(), high.x(), high.y(), high.z()}, false);
    }

    void addMeshes(const Geometry& g) {
        const auto& points = g.positions();
        const Palette palette = paletteOf(g);
        const bool mapped = std::any_of(palette.materials.begin(), palette.materials.end(), [](const Material& m) { return m.usesImages(); });
        const std::vector<Vec2> uvs = mapped ? cornerUvs(g) : std::vector<Vec2>();
        const TriMesh mesh = triangulate(g);
        const std::vector<Vec3> smooth = cornerNormals(g, mesh);
        std::vector<Vec3> normals(g.vertexCount(), Vec3::UnitY());
        for (size_t c = 0; c < mesh.tris.size() * 3; ++c) {
            const auto f = size_t(mesh.sourcePrim[c / 3]);
            const auto prim = g.prim(f);
            const auto at = std::find(prim.begin(), prim.end(), mesh.tris[c / 3][c % 3]) - prim.begin();
            if (smooth[c].allFinite()) normals[size_t(g.primStarts()[f]) + size_t(at)] = smooth[c];
        }
        // Un objeto por pieza, como en los demás formatos.
        const auto* piece = g.prims.find<int32_t>(attr::piece);
        std::map<int32_t, std::vector<size_t>> groups;
        for (size_t f = 0; f < g.primCount(); ++f) groups[piece ? std::max((*piece)[f], -1) : -1].push_back(f);
        std::vector<int32_t> local(points.size(), -1);
        for (const auto& [number, faces] : groups) {
            Node& n = meshes[number];
            n.meta = "PolyMesh";
            std::vector<int32_t> used, index, counts;
            std::vector<float> place, normal, uv, colors;
            Bounds box;
            for (size_t f : faces) {
                const auto prim = g.prim(f);
                const Vec3 color = toLinear(palette.materials[size_t(palette.ofPrim[f])].color);
                counts.push_back(int32_t(prim.size()));
                for (size_t k = prim.size(); k-- > 0;) {  // Alembic recorre las caras al revés
                    const int32_t v = prim[k];
                    const size_t corner = size_t(g.primStarts()[f]) + k;
                    if (local[size_t(v)] < 0) {
                        local[size_t(v)] = int32_t(used.size());
                        used.push_back(v);
                        const Vec3& p = points[size_t(v)];
                        box.expand(p);
                        place.insert(place.end(), {p.x(), p.y(), p.z()});
                    }
                    index.push_back(local[size_t(v)]);
                    normal.insert(normal.end(), {normals[corner].x(), normals[corner].y(), normals[corner].z()});
                    if (mapped) uv.insert(uv.end(), {uvs[corner].x(), uvs[corner].y()});
                    colors.insert(colors.end(), {color.x(), color.y(), color.z()});
                }
            }
            for (int32_t v : used) local[size_t(v)] = -1;
            bounds(n, box);
            store(n, "P", kFloat, 3, "geoScope=vtx;interpretation=point", place);
            store(n, ".faceIndices", kInt, 1, "", index);
            store(n, ".faceCounts", kInt, 1, "", counts);
            store(n, "N", kFloat, 3, param("fvr", "normal", 3, "float32_t"), normal);
            if (mapped) store(n, "uv", kFloat, 2, param("fvr", "vector", 2, "float32_t"), uv);
            else if (n.geom.contains("uv")) store(n, "uv", kFloat, 2, "", std::vector<float>(2 * index.size(), 0));
            // Uno por esquina y sin numerar: Blender no sabe leer los colores con índice.
            store(n, "Cd", kFloat, 3, param("fvr", "rgb", 3, "float32_t"), colors);
            show(n);
        }
    }

    void addCloud(const Geometry& g) {
        const auto& points = g.positions();
        std::vector<uint8_t> inFace(points.size(), 0);
        for (int32_t v : g.vertices()) inFace[size_t(v)] = 1;
        const auto* size = g.points.find<float>(attr::size);
        const Materials look(g);
        std::vector<float> place, widths, colors;
        std::vector<uint64_t> ids;
        Bounds box;
        for (size_t i = 0; i < points.size(); ++i) {
            if (inFace[i]) continue;
            const Vec3 c = toLinear(look.point(i).color), &p = points[i];
            box.expand(p);
            place.insert(place.end(), {p.x(), p.y(), p.z()});
            colors.insert(colors.end(), {c.x(), c.y(), c.z()});
            widths.push_back(size ? (*size)[i] : 0.01f);
            ids.push_back(ids.size());
        }
        if (ids.empty()) return;
        cloud.meta = "Points";
        bounds(cloud, box);
        store(cloud, "P", kFloat, 3, "geoScope=vtx;interpretation=point", place);
        store(cloud, ".pointIds", kUint64, 1, "", ids);
        store(cloud, ".widths", kFloat, 1, param("vtx", "", 1, "float32_t"), widths);
        store(cloud, "Cd", kFloat, 3, param("vtx", "rgb", 3, "float32_t"), colors);
        show(cloud);
    }

    // --- El árbol

    static void header(std::string& headers, uint32_t info) {
        put(headers, info | uint32_t(2) << 2 | uint32_t(255) << 20);  // los números, de 32 bits; las notas, detrás
    }
    static void text(std::string& to, std::string_view s) {
        put(to, uint32_t(s.size()));
        to += s;
    }
    void property(std::vector<uint64_t>& parts, std::string& headers, const std::string& name, const Channel& c) {
        const bool still = std::all_of(c.places.begin(), c.places.end(), [&](uint64_t p) { return p == c.places.front(); });
        uint32_t info = (c.array ? 2u : 1u) | uint32_t(c.pod) << 4 | 0x100 | 0x400 | uint32_t(c.extent) << 12;
        if (still) info |= 0x800;
        header(headers, info);
        put(headers, uint32_t(c.places.size()));
        put(headers, uint32_t(1));  // los tiempos de la animación
        text(headers, name);
        text(headers, c.meta);
        std::vector<uint64_t> blocks;
        for (size_t i = 0; i < (still ? 1 : c.places.size()); ++i) {
            blocks.push_back(c.places[i]);
            if (c.array) blocks.push_back(kIsData);
        }
        parts.push_back(group(blocks));
    }
    void compound(std::vector<uint64_t>& parts, std::string& headers, const std::string& name, const std::string& meta, uint64_t place) {
        header(headers, 0);
        text(headers, name);
        text(headers, meta);
        parts.push_back(place);
    }
    uint64_t closed(std::vector<uint64_t> parts, const std::string& headers) {
        parts.push_back(data(headers));
        return group(parts);
    }

    uint64_t object(const Node& n) {
        std::vector<uint64_t> geom, extra, top;
        std::string geomHeaders, extraHeaders, topHeaders;
        for (const auto& [name, c] : n.geom) {
            if (name == "Cd") property(extra, extraHeaders, name, c);
            else property(geom, geomHeaders, name, c);
        }
        compound(geom, geomHeaders, ".arbGeomParams", "", closed(extra, extraHeaders));
        compound(top, topHeaders, ".geom", "schema=AbcGeom_" + n.meta + "_v1;schemaBaseType=AbcGeom_GeomBase_v1", closed(geom, geomHeaders));
        property(top, topHeaders, "visible", n.visible);
        return group({closed(top, topHeaders), data(digest(topHeaders) + digest({}))});
    }

    void finish() {
        std::vector<uint64_t> top{0};
        std::string headers;
        const auto add = [&](const std::string& name, const Node& n) {
            text(headers, name);
            headers += '\xff';
            text(headers, "schema=AbcGeom_" + n.meta + "_v1;schemaBaseType=AbcGeom_GeomBase_v1;schemaObjTitle=AbcGeom_" + n.meta + "_v1:.geom");
            top.push_back(object(n));
        };
        for (const auto& [number, n] : meshes) add(number < 0 ? "malla" : "pieza_" + std::to_string(number), n);
        if (!cloud.visible.places.empty()) add("puntos", cloud);
        if (top.size() == 1) throw std::runtime_error("No hay ninguna malla ni partículas que guardar");
        top[0] = closed({}, {});
        top.push_back(data(headers + digest({}) + digest(headers)));
        std::string times;
        const auto sampling = [&](uint32_t count, double step, double from) {
            put(times, count);
            put(times, step);
            put(times, uint32_t(1));
            put(times, from);
        };
        sampling(1, 1, 0);
        sampling(uint32_t(frames), 1. / fps, double(first) / fps);
        const int32_t fileVersion = 0, version = 10803;
        std::string a, b;
        put(a, fileVersion);
        put(b, version);
        const uint64_t root = group({data(a), data(b), group(top),
                                     data("FramesPerTimeUnit=" + std::to_string(fps) + ";_ai_AlembicVersion=Alembic 1.8.3;_ai_Application=Fracture Fusion"), data(times), kIsData});
        std::string place;
        put(place, root);
        out.patch(8, place);
        out.patch(5, "\xff");
        out.commit();
    }
};

AbcWriter::AbcWriter(std::filesystem::path path, int first, int fps) : impl_(std::make_unique<Impl>(std::move(path), first, fps)) {}
AbcWriter::~AbcWriter() = default;

void AbcWriter::add(const Geometry& g) {
    Impl& w = *impl_;
    for (auto& [number, n] : w.meshes) n.present = false;
    w.cloud.present = false;
    if (g.primCount()) w.addMeshes(g);
    w.addCloud(g);
    for (auto& [number, n] : w.meshes)
        if (!n.present) w.hide(n);
    if (!w.cloud.present) w.hide(w.cloud);
    ++w.frames;
}
void AbcWriter::finish() { impl_->finish(); }

}  // namespace ff::formats
