#pragma once

#include "ff/geometry.h"
#include "ff/image.h"

#include <memory>
#include <mutex>
#include <span>

namespace ff {

/// Imagen lista para pegarla en una superficie. El punto (0, 0) es la esquina
/// de abajo a la izquierda, y se repite en todas direcciones.
class Texture {
public:
    explicit Texture(Image image);
    /// Fotografía con luz por encima del blanco, de un HDR o un EXR.
    explicit Texture(const Picture& picture);
    int width() const { return width_; }
    int height() const { return height_; }
    /// En las que tienen más luz que el blanco, lo que se vería en pantalla; se calcula la primera vez.
    const Image& image() const;

    /// Color entre los cuatro píxeles más cercanos, como se ve en pantalla.
    Vec3 sample(const Vec2& uv) const;
    /// Opacidad, de 0 a 1. Las hojas y el pelo se recortan con ella.
    float alpha(const Vec2& uv) const;
    bool hasAlpha() const { return hasAlpha_; }

    /// Cierto si guarda luz por encima del blanco.
    bool hasLight() const { return !light_.empty(); }
    /// Cantidad de luz de un píxel, con la primera fila arriba. En las imágenes corrientes, 1 es el blanco.
    Vec3 light(int x, int y) const;
    size_t byteSize() const;
    /// Claridad del color, para la rugosidad y el relieve.
    float level(const Vec2& uv) const;

private:
    int width_, height_;
    bool hasAlpha_ = false;
    mutable Image image_;
    mutable std::once_flag shown_;
    std::vector<uint32_t> light_;  ///< Como en los archivos HDR: tres valores de 8 bits y el exponente común.
};

/// Imágenes que usan los materiales. La geometría solo lleva su número, así que
/// una imagen ocupa memoria una vez aunque la usen mil piezas.
namespace textures {

/// Número de la imagen de un archivo: el mismo mientras el archivo no cambie.
/// Lanza std::runtime_error si no se puede leer.
int32_t add(const std::filesystem::path& path);
/// Imagen que venía dentro de otro archivo, sin descodificar.
int32_t add(std::string bytes, const std::string& name);

/// La misma imagen sin recortes, para los materiales que mandan no usarlos.
int32_t addOpaque(int32_t id);
/// Mapa de normales de estilo DirectX, con el verde dado la vuelta.
int32_t addFlipped(const std::filesystem::path& path);
/// Cierto si la imagen es azulada como un mapa de normales, y no gris como una de relieve.
bool isNormalMap(int32_t id);

/// Nulo si no hay ninguna con ese número o su archivo ya no se puede leer.
std::shared_ptr<const Texture> get(int32_t id);

struct Source {
    std::filesystem::path path;  ///< Vacía si venía dentro de otro archivo.
    std::string bytes;           ///< El archivo de imagen, tal cual.
};
Source source(int32_t id);

}  // namespace textures

/// Dice qué lugar de la imagen toca en cada lugar de la superficie.
///
/// Cada cara guarda una proyección que parte de la posición original de los
/// puntos (`attr::rest`), no de la actual. Así la imagen acompaña a la
/// superficie aunque se mueva, se deforme o se rompa. Las caras sin proyección
/// reciben la imagen de frente, a una repetición por metro.
class TextureMap {
public:
    explicit TextureMap(const Geometry& geometry);
    const Vec3& rest(int32_t point) const { return (*rest_)[size_t(point)]; }
    Vec2 at(size_t prim, const Vec3& rest) const;
    /// Lo mismo para las esquinas de un trozo de la cara, continuas entre sí.
    void piece(size_t prim, std::span<const Vec3> rests, Vec2* out) const;
    /// Cada cuánto se repite la coordenada horizontal al dar la vuelta, o 0 si no da vueltas.
    float turnLength(size_t prim) const;
    /// Cierto en los polos, donde la coordenada horizontal no significa nada.
    bool onAxis(size_t prim, const Vec3& rest) const;

private:
    const Geometry& geometry_;
    const std::vector<Vec3>*rest_, *u_, *v_, *origin_;
};

struct ProjectionOptions {
    enum class Mode { Box, Plane, Cylinder, Sphere } mode = Mode::Box;
    int axis = 2;               ///< Hacia dónde mira el plano: 0 X, 1 Y, 2 Z.
    bool fit = false;           ///< La imagen cubre el objeto entero una vez.
    float width = 1, height = 1;  ///< Metros que ocupa la imagen.
    float turn = 0;             ///< Grados, en sentido contrario a las agujas del reloj.
    Vec2 move = Vec2::Zero();   ///< En partes de la imagen.
    int repeat = 1, repeatUp = 1;  ///< Repeticiones en el cilindro y la esfera.
};
void projectTexture(Geometry& geometry, const ProjectionOptions& options);

/// Coordenada de cada esquina de cada cara, en el orden de `vertices()`. Las de
/// una misma cara son continuas aunque la superficie dé la vuelta.
std::vector<Vec2> cornerUvs(const Geometry& geometry);

/// Pone a cada esquina su coordenada. Las caras de más de tres lados cuya imagen
/// está torcida se dividen en triángulos. Una coordenada que no es un número deja
/// la cara sin proyección.
void setCornerUvs(Geometry& geometry, std::span<const Vec2> corners);

/// Guarda la posición actual como original, si no había una guardada.
void keepRest(Geometry& geometry);

}  // namespace ff
