#pragma once

#include "light_cache.h"
#include "ray_tree.h"
#include "sky_photo.h"
#include "tracer_scene.h"

#include <array>
#include <memory>
#include <vector>

namespace ff {

/// Imagen con copias cada vez más pequeñas, para las superficies que se ven de lejos.
class SmallCopies {
public:
    explicit SmallCopies(std::shared_ptr<const Texture> image);
    /// Color lineal. `level` es 0 para la imagen entera y suma 1 cada vez que se reduce a la mitad.
    Vec3 sample(const Vec2& uv, int level) const;
    /// Tal cual, sin convertir a lineal.
    Vec3 raw(const Vec2& uv, int level) const;
    float alpha(const Vec2& uv, int level) const;
    /// Mitad del logaritmo del número de píxeles.
    float detail() const { return detail_; }

private:
    struct Level {
        int width, height;
        const uint8_t* pixels;
    };
    template <class Fn>
    auto blend(const Vec2& uv, int level, const Fn& read) const;
    std::shared_ptr<const Texture> image_;
    std::vector<std::vector<uint8_t>> made_;
    std::vector<Level> levels_;
    float detail_ = 0;
};

/// Números repartidos por igual entre las muestras de un píxel, para lo primero que se decide en cada una.
class Spread {
public:
    Spread(uint64_t pixel, uint32_t index) : starts_(Dice::keyOf(pixel) | 1), index_(index) {}
    float operator()(uint32_t which) const;

private:
    uint64_t starts_;
    uint32_t index_;
};

struct Hit {
    float t = std::numeric_limits<float>::max();
    Vec3 face, normal;           ///< Normal de la cara y normal suavizada, hacia fuera.
    const Material* material = nullptr;
    int32_t triangle = -1;       ///< En las bolas y el suelo, -1.
    float u = 0, v = 0;          ///< Lugar dentro del triángulo.
    float lightPdf = 0;  ///< Por unidad de área, si es una luz que se busca a propósito.
};

/// Cómo seguir la luz.
struct TraceOptions {
    int bounces = 10;
    LightCache* cache = nullptr;     ///< Con él, casi todos los recorridos acaban en el segundo rebote.
    const Spread* spread = nullptr;
    float pixel = 0;                 ///< Ángulo que abarca un píxel; con 0, las imágenes se leen siempre enteras.
    float limit = 8;                 ///< Lo más que puede sumar de golpe la luz indirecta.
    bool only = false;               ///< Solo lo primero que se ve: ni luz directa ni rebotes.
    float cut = -1;                  ///< De 0 a 1: decide si se ven los bordes a medio recortar. Negativo: al azar.
};

/// Lo primero que ve un rayo, para saber dónde estaba en el fotograma anterior.
struct FirstSeen {
    int32_t triangle = -1, ball = -1;  ///< -1 y -1: suelo, si `found`, o cielo.
    bool found = false;
    float u = 0, v = 0;
    Vec3 point = Vec3::Zero();
};

/// Sigue la luz por la escena con el procesador.
struct LightTracer : TracerScene {
    LightTracer(const Geometry& g, const OrbitCamera& view, int w, int h, bool clear) : TracerScene(g, view, w, h, clear) {}

    /// Prepara el árbol y las tablas. Con `before`, aprovecha los suyos si los triángulos son los mismos.
    void prepare(LightTracer* before = nullptr);
    /// Luz que llega por el rayo. Anota en `seen` lo primero que encuentra.
    Vec3 trace(Ray ray, Dice& dice, PixelSample& seen, const TraceOptions& options = {}, FirstSeen* first = nullptr) const;
    /// Rayo que sale de un punto de la imagen, en píxeles.
    Ray cameraRay(float px, float py, Dice& dice) const;
    /// Lo mismo sin el desenfoque de la lente.
    Ray straightRay(float px, float py) const;

    RayTree mesh;

private:
    enum Kind : uint8_t { kCutout = 1, kGlass = 2, kSkin = 4 };
    using Corners = std::array<Vec2, 3>;

    Vec2 imageAt(size_t i, float u, float v) const;
    std::pair<Vec2, Vec2> imageChange(size_t i, float u, float v) const;
    int levelOf(size_t i, int32_t image, float footprint) const;
    float opacity(size_t i, float u, float v, float footprint) const;
    Material painted(size_t i, float u, float v, float footprint, bool whole) const;
    Vec3 detailed(const Hit& hit, float footprint) const;
    Vec3 embossed(const Hit& hit) const;
    Vec3 strand(const Hit& hit) const;
    Vec3 skyLight(const Vec3& d) const;
    Hit closest(const Ray& ray, float pick, float pixel) const;
    Vec3 passes(Ray ray, Dice& dice, float pixel) const;
    template <class Reflects, class Number>
    Vec3 directLight(const Vec3& p, const Reflects& reflects, Dice& dice, const Number& number, float pixel) const;
    /// Por dónde sale la luz que entra en la piel, y cuánta. Falso si no sale.
    bool throughSkin(const Vec3& p, const Vec3& n, const Material& m, Dice& dice, Vec3& out, Vec3& outNormal, Vec3& weight) const;

    std::vector<uint8_t> kinds;         ///< De cada triángulo.
    bool cutouts = false;
    std::vector<Corners> uvs;           ///< Solo si hay imágenes.
    std::vector<float> detail;          ///< Logaritmo de las repeticiones de la imagen por metro.
    std::vector<std::shared_ptr<const SmallCopies>> copies;  ///< Por número de imagen.
    std::shared_ptr<const SkyPhoto> photo;
};

}  // namespace ff
