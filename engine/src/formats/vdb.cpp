// OpenVDB, el formato de humo y fuego de Blender, Houdini y Nuke. Se escribe a
// mano, sin su biblioteca: versión 224, sin comprimir y con números de 16 bits.
//
// Los datos van en un árbol de tres niveles de cubos de 32, 16 y 8 celdas de
// lado, y solo se guardan los cubos en los que hay algo.
#include "formats/formats.h"

#include "ff/files.h"
#include "ff/volume.h"

#include <Eigen/Core>

#include <algorithm>
#include <array>
#include <functional>

namespace ff::formats {
namespace {

void text(std::string& out, std::string_view s) {
    put(out, uint32_t(s.size()));
    out += s;
}

template <int kBits>
struct Mask {
    std::array<uint64_t, size_t(1) << (3 * kBits - 6)> words{};
    void set(size_t i) { words[i >> 6] |= uint64_t(1) << (i & 63); }
    void write(std::string& out) const {
        for (uint64_t w : words) put(out, w);
    }
};

/// Número de un hijo dentro de su cubo: Z varía más rápido.
template <int kBits>
size_t childIndex(int x, int y, int z) {
    return (size_t(x) << (2 * kBits)) | (size_t(y) << kBits) | size_t(z);
}

struct Leaf {
    std::array<int, 3> at;  ///< Número de cubo en cada eje.
    Mask<3> on;
    std::vector<Eigen::half> values;  ///< Solo los que no son cero.
};

/// Marca de que solo se guardan los valores encendidos y el resto son el fondo.
constexpr char kOnlyActive = 0;

using Value = std::function<float(int, int, int)>;

void writeGrid(std::string& out, const std::string& name, const Volume& v, const Value& value) {
    // Los cubos, en el orden del árbol.
    std::vector<Leaf> leaves;
    std::array<int, 3> blocks;
    for (size_t k = 0; k < 3; ++k) blocks[k] = (v.size[k] + 7) / 8;
    const auto addLeaf = [&](int bx, int by, int bz) {
        Leaf leaf{{bx, by, bz}, {}, {}};
        for (int x = 0; x < 8; ++x)
            for (int y = 0; y < 8; ++y)
                for (int z = 0; z < 8; ++z) {
                    const int gx = bx * 8 + x, gy = by * 8 + y, gz = bz * 8 + z;
                    if (gx >= v.size[0] || gy >= v.size[1] || gz >= v.size[2]) continue;
                    const float d = value(gx, gy, gz);
                    if (!(d > 0)) continue;
                    leaf.on.set(childIndex<3>(x, y, z));
                    leaf.values.push_back(Eigen::half(std::min(d, 65504.f)));
                }
        if (!leaf.values.empty()) leaves.push_back(std::move(leaf));
    };
    struct Branch {
        Mask<4> children;
        size_t index;  ///< Dentro del nivel de arriba.
        size_t first, count;
    };
    std::vector<Branch> branches;
    for (int x = 0; x < blocks[0]; x += 16)
        for (int y = 0; y < blocks[1]; y += 16)
            for (int z = 0; z < blocks[2]; z += 16) {
                Branch b{{}, childIndex<5>(x / 16, y / 16, z / 16), leaves.size(), 0};
                for (int i = x; i < std::min(x + 16, blocks[0]); ++i)
                    for (int j = y; j < std::min(y + 16, blocks[1]); ++j)
                        for (int k = z; k < std::min(z + 16, blocks[2]); ++k) {
                            const size_t before = leaves.size();
                            addLeaf(i, j, k);
                            if (leaves.size() > before) b.children.set(childIndex<4>(i - x, j - y, k - z));
                        }
                b.count = leaves.size() - b.first;
                if (b.count) branches.push_back(b);
            }

    // Cabecera de la rejilla, con el lugar de cada parte.
    text(out, name);
    text(out, "Tree_float_5_4_3_HalfFloat");
    text(out, "");
    const size_t places = out.size();
    out.append(24, '\0');
    const auto mark = [&](size_t k) {
        const auto here = int64_t(out.size());
        std::memcpy(out.data() + places + 8 * k, &here, 8);
    };
    mark(0);
    put(out, uint32_t(2));  // solo se guardan los valores encendidos
    put(out, uint32_t(3));
    text(out, "class");
    text(out, "string");
    text(out, "fog volume");
    text(out, "is_saved_as_half_float");
    text(out, "bool");
    text(out, std::string_view("\1", 1));
    text(out, "name");
    text(out, "string");
    text(out, name);

    // De celdas a metros. El centro de la primera celda es el punto (0, 0, 0) de la rejilla.
    text(out, "UniformScaleTranslateMap");
    const double side = double(v.voxel);
    const auto vector = [&](double x, double y, double z) { put(out, x), put(out, y), put(out, z); };
    vector(double(v.origin.x()) + side / 2, double(v.origin.y()) + side / 2, double(v.origin.z()) + side / 2);
    vector(side, side, side);
    vector(side, side, side);
    vector(1 / side, 1 / side, 1 / side);
    vector(1 / (side * side), 1 / (side * side), 1 / (side * side));
    vector(0.5 / side, 0.5 / side, 0.5 / side);

    // Forma del árbol.
    put(out, int32_t(1));
    put(out, float(0));  // fondo
    put(out, uint32_t(0));
    put(out, uint32_t(branches.empty() ? 0 : 1));
    if (!branches.empty()) {
        for (int k = 0; k < 3; ++k) put(out, int32_t(0));
        Mask<5> top;
        for (const Branch& b : branches) top.set(b.index);
        top.write(out);
        Mask<5>().write(out);
        out += kOnlyActive;
        for (const Branch& b : branches) {
            b.children.write(out);
            Mask<4>().write(out);
            out += kOnlyActive;
            for (size_t i = b.first; i < b.first + b.count; ++i) leaves[i].on.write(out);
        }
    }
    mark(1);
    for (const Leaf& leaf : leaves) {
        leaf.on.write(out);
        out += kOnlyActive;
        for (Eigen::half h : leaf.values) put(out, h);
    }
    mark(2);
}

}  // namespace

std::string writeVdb(const Geometry& g, bool empty) {
    if (g.volumes.empty() && !(empty && g.pointCount() == 0)) throw CookError("En VDB solo se guarda humo y fuego, y aquí no hay");
    for (const auto& v : g.volumes)
        for (int n : v->size)
            if (n > 4096) throw CookError("El humo tiene demasiadas celdas para guardarlo en VDB");
    std::string out;
    put(out, int64_t(0x56444220));
    put(out, uint32_t(224));
    put(out, uint32_t(10));
    put(out, uint32_t(0));
    out += '\1';  // cada rejilla dice dónde empieza
    // Aquí va un identificador; el mismo contenido da siempre el mismo archivo.
    out += "00000000-0000-4000-8000-000000000000";
    put(out, uint32_t(0));
    const size_t count = out.size();
    put(out, int32_t(0));
    int32_t grids = 0;
    for (size_t i = 0; i < g.volumes.size(); ++i) {
        const Volume& v = *g.volumes[i];
        const std::string ending = i ? "_" + std::to_string(i + 1) : "";
        writeGrid(out, "density" + ending, v, [&](int x, int y, int z) { return v.densityAt(x, y, z); });
        ++grids;
        if (std::none_of(v.heat.begin(), v.heat.end(), [](uint8_t h) { return h > 0; })) continue;
        writeGrid(out, "flame" + ending, v, [&](int x, int y, int z) { return v.heatAt(x, y, z); });
        ++grids;
    }
    if (!grids) {
        writeGrid(out, "density", Volume(), [](int, int, int) { return 0.f; });
        ++grids;
    }
    std::memcpy(out.data() + count, &grids, 4);
    return out;
}

}  // namespace ff::formats
