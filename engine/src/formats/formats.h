#pragma once

#include "ff/look.h"
#include "ff/mesh_io.h"
#include "ff/node_type.h"

#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>

namespace ff::formats {

/// Cómo ha quedado cada punto de un archivo dentro de la geometría.
struct Placement {
    std::vector<int32_t> source;  ///< Número que tenía en el archivo.
    Vec3 center = Vec3::Zero();
    float scale = 1;
};

/// Lo que trae un archivo, antes de convertirlo en geometría.
struct Parts {
    std::vector<Vec3> positions;
    std::vector<int32_t> starts{0}, vertices;
    std::vector<Vec2> uvs;  ///< De cada esquina, o vacío. kNoUv en las que no tienen.
    std::vector<Material> materials;
    std::vector<int32_t> material;  ///< De cada cara, o vacío. -1 si no tiene.
    std::vector<Vec3> pointColors;  ///< De cada punto, o vacío.
    struct Placement* placement = nullptr;  ///< Si no es nulo, assemble() anota aquí lo que hace con cada punto.

    void closeFace(int32_t m = -1) {
        starts.push_back(int32_t(vertices.size()));
        material.push_back(m);
    }
};
inline const Vec2 kNoUv = Vec2::Constant(std::numeric_limits<float>::quiet_NaN());

/// Comprueba los datos, une los puntos repetidos y ajusta el tamaño.
Geometry assemble(Parts parts, const ImportOptions& options);

void warn(const ImportOptions& options, std::string text);
/// Anota un archivo del que depende el resultado, exista o no.
void needs(const ImportOptions& options, const std::filesystem::path& file);

/// Materiales distintos de una geometría y el que usa cada cara.
struct Palette {
    std::vector<Material> materials;
    std::vector<int32_t> ofPrim;
    bool own = false;  ///< Cierto si alguna cara tiene uno puesto a propósito.
};
Palette paletteOf(const Geometry& geometry);

Parts readObj(std::string_view text, const std::filesystem::path& folder, const ImportOptions& options);
Parts readStl(std::string_view bytes);
Parts readPly(std::string_view bytes);
Parts readFbx(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options);
Parts readGltf(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options);

void writeObj(const Geometry& geometry, const std::filesystem::path& path);
/// Humo y fuego. `empty`: si no hay nada de nada, da un archivo sin humo en vez de fallar.
std::string writeVdb(const Geometry& geometry, bool empty = false);

struct VdbOptions {
    std::string density, heat;  ///< Nombre de cada rejilla. Vacío: la de costumbre.
    double thickness = 1;       ///< Por cuánto se multiplica la densidad.
    double opacity = 8, scale = 1;
    Vec3 color = Vec3::Constant(0.75f);
    bool zUp = false;
};
/// Humo y fuego de un archivo de OpenVDB. Lanza std::runtime_error.
Geometry readVdb(std::string_view bytes, const VdbOptions& options, const std::function<void(std::string)>& warn);
std::string writeStl(const Geometry& geometry);
std::string writePly(const Geometry& geometry);
std::string writeGlb(const Geometry& geometry);

/// USD en texto, con uno o varios fotogramas, que van en orden. Lo que no cambia
/// se escribe una sola vez. Sin finish() no queda ningún archivo.
class UsdWriter {
public:
    UsdWriter(std::filesystem::path path, int first, int last, int fps);
    ~UsdWriter();
    void add(const Geometry& geometry, int frame);
    void finish();

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

/// Nombres de las imágenes para un archivo que las lleva aparte. Las que venían
/// dentro de otro se guardan al lado, sin pisar ninguna distinta.
class ImageFiles {
public:
    explicit ImageFiles(std::filesystem::path owner) : path_(std::move(owner)) {}
    std::filesystem::path of(int32_t id);

private:
    std::filesystem::path path_;
    std::map<int32_t, std::filesystem::path> saved_;
};

/// Personaje de un archivo: cómo mover sus puntos, en el orden de `Parts`.
struct Rig {
    struct Clip {
        std::string name;
        double seconds = 0;
    };
    virtual ~Rig() = default;
    /// Puntos en un momento de una animación. Se puede llamar desde varios hilos.
    virtual std::vector<Vec3> pose(size_t clip, double seconds) const = 0;
    std::vector<Clip> clips;
};
std::unique_ptr<Rig> gltfRig(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts);
std::unique_ptr<Rig> fbxRig(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts);

/// Lee números de un archivo binario sin salirse de él. Lanza CookError.
class ByteReader {
public:
    ByteReader(std::string_view bytes, bool bigEndian = false) : bytes_(bytes), swap_(bigEndian) {}
    template <class T>
    T read() {
        char raw[sizeof(T)];
        const std::string_view from = take(sizeof(T));
        for (size_t i = 0; i < sizeof(T); ++i) raw[i] = from[swap_ ? sizeof(T) - 1 - i : i];
        T value;
        std::memcpy(&value, raw, sizeof(T));
        return value;
    }
    std::string_view take(size_t count) {
        if (count > bytes_.size()) throw CookError("El archivo está cortado o dañado");
        const auto part = bytes_.substr(0, count);
        bytes_.remove_prefix(count);
        return part;
    }
    size_t left() const { return bytes_.size(); }

private:
    std::string_view bytes_;
    bool swap_;
};

template <class T>
void put(std::string& out, T value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof value);
}

/// Parte un texto en palabras separadas por espacios y saltos de línea.
class Words {
public:
    explicit Words(std::string_view text) : text_(text) {}
    std::string_view next();
    double number();
    std::string_view rest() const { return text_; }

private:
    std::string_view text_;
};

}  // namespace ff::formats
