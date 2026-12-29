#pragma once

#include "ff/attributes.h"
#include "ff/picture.h"
#include "ff/volume.h"

namespace ff {

/// Nombres de atributos con significado para el motor.
namespace attr {
inline constexpr std::string_view position = "P";     ///< Vec3 por punto
inline constexpr std::string_view piece = "piece";    ///< int por punto y por cara
inline constexpr std::string_view inside = "inside";  ///< int por cara: 1 si la creó un corte
inline constexpr std::string_view velocity = "v";     ///< Vec3 por punto, en metros por segundo
inline constexpr std::string_view size = "size";      ///< float por punto: diámetro de una partícula, en metros
inline constexpr std::string_view age = "age";        ///< float por punto: de 0 al nacer a 1 al morir
inline constexpr std::string_view color = "color";    ///< Vec3 por punto o por cara, de 0 a 1
/// int por punto: los puntos seguidos con el mismo número forman una curva.
inline constexpr std::string_view curve = "curve";
/// int por punto: 1 si la curva vuelve a su principio.
inline constexpr std::string_view closed = "closed";
/// Vec3 por punto: dónde estaba al ponerle la textura.
inline constexpr std::string_view rest = "rest";
/// float por punto: distinto de 0 en los puntos sujetos de una tela o un cuerpo blando.
inline constexpr std::string_view pin = "pin";
/// Vec3 por punto: color pintado a mano sobre las caras, de 0 a 1 y ya
/// multiplicado por `paintAmount`. Lo que se ve es material·(1 - cantidad) + pintura.
inline constexpr std::string_view paint = "paint";
/// float por punto: cuánto tapa la pintura al material, de 0 a 1.
inline constexpr std::string_view paintAmount = "paint_amount";
}  // namespace attr

/// Geometría que viaja entre nodos: puntos, caras poligonales y sus atributos.
///
/// Es un valor. Copiarla comparte los datos hasta que una copia los edita.
class Geometry {
public:
    AttributeTable points;
    AttributeTable prims;   ///< Una fila por cara.
    AttributeTable detail;  ///< Una sola fila, para el objeto completo.
    std::vector<std::shared_ptr<const Volume>> volumes;  ///< Humo y fuego.
    std::shared_ptr<const Picture> picture;  ///< En los nodos de composición, el resultado es una imagen.

    Geometry();

    /// Cada cara ocupa `vertices[starts[i] .. starts[i+1])`, con índices de punto
    /// en sentido antihorario vista desde fuera.
    static Geometry fromPolygons(std::vector<Vec3> positions, std::vector<int32_t> starts,
                                 std::vector<int32_t> vertices);
    static Geometry fromPoints(std::vector<Vec3> positions);

    size_t pointCount() const { return points.size(); }
    size_t primCount() const { return topology_->starts.size() - 1; }
    size_t vertexCount() const { return topology_->vertices.size(); }

    const std::vector<Vec3>& positions() const;
    std::vector<Vec3>& editPositions();

    std::span<const int32_t> prim(size_t index) const;
    const std::vector<int32_t>& primStarts() const { return topology_->starts; }
    const std::vector<int32_t>& vertices() const { return topology_->vertices; }

    /// Cambia las caras. Lanza std::invalid_argument si algún índice no existe.
    void setTopology(std::vector<int32_t> starts, std::vector<int32_t> vertices);

    /// Añade otra geometría a continuación, sin fusionar puntos.
    void append(const Geometry& other);

    Bounds bounds() const;
    size_t byteSize() const;

private:
    struct Topology {
        std::vector<int32_t> starts{0};
        std::vector<int32_t> vertices;
    };
    std::shared_ptr<const Topology> topology_;
};

}  // namespace ff
