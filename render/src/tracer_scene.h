#pragma once

#include "ff/bvh.h"
#include "ff/look.h"
#include "ff/mesh_ops.h"
#include "ff/render/camera.h"
#include "ff/texture.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ff {

constexpr float kPiF = float(kPi);

/// Secuencia rápida y repetible para cada píxel y cada muestra. `trace.comp` calcula la misma.
class Dice {
public:
    Dice(uint64_t pixel, uint64_t sample) : state_(mix(pixel * 0x9e3779b97f4a7c15ull ^ keyOf(sample))) {}
    float operator()() { return float(mix(state_ += 0x9e3779b97f4a7c15ull) >> 40) * 0x1.0p-24f; }
    static uint64_t keyOf(uint64_t sample) { return mix(sample + 0x632be59bd9b4e019ull); }

private:
    static uint64_t mix(uint64_t x) {
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return x ^ (x >> 31);
    }
    uint64_t state_;
};

inline float luminance(const Vec3& c) { return c.dot(Vec3(0.2126f, 0.7152f, 0.0722f)); }
inline Vec3 linear(const Vec3& c) { return toLinear(c); }
inline Vec3 mix(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

/// Volumen y los bloques por los que un rayo puede pasar de largo.
struct Smoke {
    std::shared_ptr<const Volume> volume;
    Vec3 lo, hi, color;
    float voxel;
    int nx, ny, nz, bx, by, bz;
    std::vector<uint8_t> busy;  ///< Bloques de 8³ celdas con algo dentro o al lado.
    std::vector<float> thickness, heat;  ///< Solo si se calcula en el procesador.

    explicit Smoke(std::shared_ptr<const Volume> from);
    void prepareCpu();

    /// Avanza por el rayo sumando grosor y luz de las llamas. Devuelve la
    /// distancia a la que el grosor supera `limit`, o un valor negativo.
    float march(const Ray& ray, float limit, float jitter, float& depth, Vec3* light) const;

private:
    bool cross(const Ray& ray, float& first, float& last) const;
    float sample(const Vec3& p, float* h) const;
};

/// Escena lista para seguir la luz por ella, en el procesador o en la tarjeta gráfica.
struct TracerScene {
    int width, height;
    bool transparent = false;
    SceneSettings scene;
    // Cámara
    Vec3 eye, right, up, forward;
    float scaleY, focus;
    // Objetos
    std::vector<Vec3> positions, corners;
    std::vector<Triangle> tris;
    std::vector<Material> materials;  ///< De cada cara, con el color ya lineal.
    std::vector<int32_t> triMaterial;
    std::vector<Vec4> paint;  ///< De cada punto: color pintado por su cantidad, y la cantidad. Vacía si no hay pintura.
    std::vector<std::shared_ptr<const Texture>> images;  ///< Por número; solo las que se usan.
    Geometry skin;                                       ///< Para saber dónde cae cada imagen.
    std::unique_ptr<TextureMap> map;
    struct Ball {
        Vec3 center;
        float radius;
        Material material;
        int32_t point = 0;  ///< Punto de la geometría.
    };
    std::vector<Ball> balls;
    BoxTree ballTree;
    std::vector<Smoke> smokes;
    // Luces
    Vec3 sunDirection, sunLight, zenith, horizon;
    float sunCosine;
    std::shared_ptr<const Texture> environment;  ///< Fotografía que hace de cielo, o nulo.
    std::vector<int32_t> lamps;
    std::vector<float> lampSums, lampPdf;
    Material groundMaterial;
    float groundHeight = 0, epsilon = 1e-4f, reach = 1;
    float brightness = 1;  ///< De luz de la escena a luz de la imagen.

    /// Lanza std::invalid_argument si el tamaño no es válido.
    TracerScene(const Geometry& g, const OrbitCamera& view, int w, int h, bool transparent);

private:
    void prepareObjects(const Geometry& g);
    void preparePaint(const Geometry& g);
    void prepareLights();
};

/// Color y opacidad de lo que se ve en una muestra de un píxel.
struct PixelSample {
    Vec3 light = Vec3::Zero();
    float alpha = 0;  ///< 1 si se ha encontrado algo, 0 si solo se ve el cielo.
    Vec3 albedo = Vec3::Ones();
    float depth = 0;
    Vec3 normal = Vec3::Zero();
    float unused = 0;  ///< Mismo tamaño que en trace.comp.
};
static_assert(sizeof(PixelSample) == 48);

/// Parte de los números de una muestra que es igual en todos los píxeles.
struct SampleKey {
    uint64_t dice, fixed;
    float x, y;  ///< Avance dentro del píxel, de 0 a 1.
    explicit SampleKey(uint64_t sample);
};

/// Parte de la luz que devuelve el brillo de microfacetas, según el ángulo y la
/// rugosidad. Lo que falta hasta 1 son rebotes entre microfacetas que la fórmula
/// no cuenta; sin compensarlo, el metal rugoso se vería demasiado oscuro.
constexpr int kGlossSize = 24;
using GlossTable = std::array<float, size_t(kGlossSize) * size_t(kGlossSize)>;
const GlossTable& glossTable();

}  // namespace ff
