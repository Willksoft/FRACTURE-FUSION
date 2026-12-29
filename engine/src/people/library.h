#pragma once

#include "ff/math.h"

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ff::people {

/// Cambio de forma del cuerpo: cuánto se mueve cada punto, en metros.
struct Shape {
    std::vector<int32_t> at;  ///< Puntos que mueve, o vacía si son todos.
    std::vector<Vec3> move;
};

/// Caras con su lugar en la imagen, una coordenada por esquina.
struct Faces {
    std::vector<int32_t> starts{0}, corners;
    std::vector<Vec2> uvs;
};

/// Cuánto sigue cada punto a cada hueso.
struct Weights {
    std::vector<int32_t> starts{0};
    std::vector<uint8_t> bones;
    std::vector<float> amounts;
};

/// Malla que se ajusta al cuerpo: ropa, pelo, ojos, dientes.
struct Part {
    std::vector<std::array<int32_t, 3>> refs;  ///< Puntos del cuerpo de los que depende cada uno.
    std::vector<Vec3> blend, offset;
    struct Scale {
        int32_t a = 0, b = 0;
        float reference = 0;  ///< Distancia entre los dos puntos en el cuerpo para el que se hizo, en metros.
    };
    std::array<Scale, 3> scale;
    Faces faces;
    std::vector<uint8_t> group;  ///< Por cara, o vacía.
    Weights weights;
    std::vector<int32_t> hides;  ///< Puntos del cuerpo que tapa.
    std::string image;
    bool normal = false;
};

struct Bone {
    std::string name;
    int parent = -1;
    std::vector<int32_t> head, tail;  ///< El extremo es la media de estos puntos.
};

/// Contenido de `personas/datos.ffper`, que prepara `tools/preparar_personas.py`.
/// Las formas y las piezas se descomprimen la primera vez que hacen falta.
class Library {
public:
    explicit Library(const std::filesystem::path& folder);
    /// La carpeta «personas» que va con el programa. Lanza std::runtime_error si falta.
    static const Library& shared();

    std::vector<Vec3> base;  ///< Cuerpo de partida, con las piezas auxiliares detrás.
    size_t bodyPoints = 0;
    Faces body;
    Weights weights;
    std::vector<Bone> bones;
    /// Giro de cada hueso en cada gesto de la cara: eje por ángulo.
    std::map<std::string, std::vector<std::pair<int, Vec3>>, std::less<>> faceUnits;
    std::vector<std::string> traits, heads, asymmetry;
    std::map<std::string, Vec3, std::less<>> skins;  ///< Tono medio de cada imagen de piel.

    int bone(std::string_view name) const;
    bool hasShape(const std::string& name) const { return blobs_.contains("shape/" + name); }
    std::shared_ptr<const Shape> shape(const std::string& name) const;
    std::shared_ptr<const Part> part(const std::string& name) const;
    std::filesystem::path image(const std::string& file) const;

private:
    struct Blob {
        size_t at = 0, size = 0, rows = 0, columns = 0;
        int bytes = 1;
        bool isSigned = false;
        float scale = 1;
    };
    struct Loose {
        std::array<Part::Scale, 3> scale;
        std::string image;
        bool normal = false;
    };
    std::vector<int32_t> whole(const std::string& name) const;
    std::vector<Vec3> vectors(const std::string& name, float unit) const;
    Faces faces(const std::string& name) const;
    Weights weightsOf(const std::string& name) const;
    const Blob& blob(const std::string& name) const;

    std::filesystem::path folder_;
    std::string data_;
    std::map<std::string, Blob, std::less<>> blobs_;
    std::map<std::string, Loose, std::less<>> loose_;
    mutable std::mutex mutex_;
    mutable std::map<std::string, std::shared_ptr<const Shape>> shapes_;
    mutable std::map<std::string, std::shared_ptr<const Part>> parts_;
};

}  // namespace ff::people
