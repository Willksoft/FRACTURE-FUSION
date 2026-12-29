#pragma once

#include "ff/geometry.h"

namespace ff {

/// Aspecto de una superficie.
struct Material {
    Vec3 color = Vec3(0.66f, 0.68f, 0.72f);  ///< Como se ve en pantalla, de 0 a 1.
    float roughness = 0.6f;
    float metal = 0;
    float emission = 0;  ///< Luz que da; 1 equivale a un papel blanco a pleno sol.
    float glass = 0;     ///< Parte de la luz que la atraviesa.
    // Números de imágenes (ff::textures), o 0 si no hay. Multiplican al valor liso.
    int32_t texture = 0, roughTexture = 0;
    int32_t bumpTexture = 0;  ///< Lo claro sobresale.
    float bump = 0;           ///< Altura del relieve entre negro y blanco, en metros.
    int32_t normalTexture = 0;  ///< Mapa de normales, con el verde hacia arriba.
    float normalAmount = 1;     ///< 0: liso. 1: como en la imagen.

    float skin = 0;           ///< Luz que entra y sale enrojecida, como en la piel. De 0 a 1.

    float hair = 0;           ///< Brillo alargado de las hebras, que van de abajo arriba en la imagen. De 0 a 1.

    bool usesImages() const { return texture || roughTexture || bumpTexture || normalTexture; }
};

/// Un tono distinto por pieza, entre 0 y 1, sin que coincidan las vecinas.
double pieceSpread(int32_t piece);

/// Materiales de una geometría. Lo que no tiene uno propio recibe el normal: gris
/// por fuera, naranja en los cortes y, en las partículas, según su edad.
class Materials {
public:
    explicit Materials(const Geometry& geometry);
    Material prim(size_t index) const;
    Material point(size_t index) const;

private:
    struct Columns {
        explicit Columns(const AttributeTable& table);
        bool read(size_t row, Material& out) const;
        const std::vector<int32_t>* own;
        const std::vector<Vec3>* color;
        const std::vector<float>*roughness, *metal, *emission, *glass, *skin, *hair, *bump, *normalAmount;
        const std::vector<int32_t>*texture, *roughTexture, *bumpTexture, *normalTexture;
    };
    Columns prims_, points_;
    const std::vector<int32_t>*piece_, *inside_;
    const std::vector<float>* age_;
};

/// Pone un material a las caras elegidas, o a los puntos si no hay caras.
/// `where`: "all", "outside" o "cuts".
void setMaterial(Geometry& geometry, const Material& material, std::string_view where);

/// Pone a cada cara el material de su número en la lista; las que tienen un
/// número negativo se quedan como estaban.
void setMaterials(Geometry& geometry, std::span<const Material> materials, std::span<const int32_t> ofPrim);

/// Luz, suelo y cámara del render final. Viaja con la geometría.
struct SceneSettings {
    bool hasCamera = false;
    Vec3 camera = Vec3(5, 3, 8), target = Vec3(0, 1, 0);
    float fov = 35;      ///< Campo de visión vertical, en grados.
    float roll = 0;      ///< Inclinación hacia un lado, en grados. Positiva: la cámara gira hacia su derecha.
    float aperture = 0;  ///< Radio de la lente en metros; más, más desenfoque.
    float sun = 3, sunHeight = 40, sunTurn = -50, sunSize = 2;  ///< Ángulos en grados.
    Vec3 sunColor = Vec3(1, 0.94f, 0.85f);
    float sky = 1;
    Vec3 skyColor = Vec3(0.55f, 0.72f, 0.95f);
    bool ground = true;
    bool autoGround = true;  ///< El suelo se pone en el punto más bajo.
    float groundHeight = 0;
    Vec3 groundColor = Vec3(0.6f, 0.6f, 0.6f);
    float exposure = 0;  ///< Pasos de fotografía: +1 es el doble de luz.

    int32_t environment = 0;    ///< Imagen de 360° (ff::textures) que rodea e ilumina la escena. 0: el cielo de color.
    float environmentTurn = 0;  ///< En grados.
    float fade = 1;             ///< 0: en negro. Para los fundidos.

    void store(Geometry& geometry) const;
    static SceneSettings of(const Geometry& geometry);
};

}  // namespace ff
