#pragma once

#include "ff/geometry.h"
#include "ff/image.h"

#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

/// Medir cuánto se parece un modelo a una imagen, qué hay que corregir y corregirlo.
///
/// La imagen se compara con el modelo visto desde el mismo lado, sin perspectiva y sin
/// tarjeta gráfica. Las medidas de lo que sobra o falta salen en metros del modelo, para
/// poder llevarlas tal cual al texto de «Objeto por piezas».
namespace ff::likeness {

/// Lado desde el que se mira. El frente del modelo mira a +Z.
enum class View {
    Front,  ///< La derecha de la imagen es +X.
    Right,  ///< De lado, con el frente hacia la izquierda de la imagen.
    Left,   ///< De lado, con el frente hacia la derecha.
    Back,
    Top     ///< Desde arriba, con el frente abajo.
};
/// «frente», «lado», «izquierda», «atrás» o «techo», sin mirar tildes ni mayúsculas.
std::optional<View> viewNamed(std::string_view name);
const char* nameOf(View view);

/// Cómo se separa el objeto del fondo de una imagen.
enum class Cut {
    Auto,   ///< Por la transparencia; si no hay, por el color del fondo si es liso, y si no, con la IA.
    Ai,     ///< Siempre con la IA.
    Ready   ///< La imagen ya viene recortada: solo se mira su transparencia.
};

struct Options {
    View view = View::Front;
    Cut cut = Cut::Auto;
    int pixels = 480;     ///< Alto al que se compara.
    bool sheet = true;    ///< Hacer también la hoja para mirarla.
};

/// Trozo del contorno que no coincide. Las medidas son metros del modelo: `right` hacia la
/// derecha de la imagen y `up` hacia arriba (en el techo, hacia el fondo).
struct Mismatch {
    bool missing = false;  ///< Cierto: está en la imagen y no en el modelo. Falso: sobra.
    Vec2 from = Vec2::Zero(), to = Vec2::Zero();
    double share = 0;      ///< Parte del objeto que ocupa, de 0 a 1.
    double thick = 0;      ///< Cuánto se separa el contorno, en metros.
    std::string text;      ///< Explicado para una persona.
};

/// Zona donde el color se separa.
struct Tint {
    Vec2 center = Vec2::Zero();
    Vec3 reference = Vec3::Zero(), model = Vec3::Zero();  ///< Como se ven en pantalla.
    double difference = 0;  ///< ΔE: por debajo de 12 se ve igual.
    std::string text;
};

struct Report {
    double silhouette = 0;  ///< Coincidencia de las siluetas: 1, calcada.
    double edge = 0;        ///< Distancia media entre los contornos, en % del alto.
    double color = 0;       ///< ΔE medio por zonas, sin contar que la foto sea más clara u oscura.
    double wider = 1;       ///< Ancho del modelo entre el de la imagen, a igual alto.
    double gain = 1;        ///< Cuánto más clara es la imagen que el modelo.
    double metersPerPixel = 0;
    std::vector<Mismatch> mismatches;  ///< De mayor a menor.
    std::vector<Tint> tints;           ///< De peor a mejor.
    Image sheet;  ///< Imagen | modelo | contornos encima | diferencias.

    /// Cierto si llega a las metas: silueta 0,93; borde 1,5 %; color 18.
    bool good() const { return silhouette >= 0.93 && edge <= 1.5 && color <= 18; }
    /// Todo en unos renglones, para leerlo o dárselo a un asistente.
    std::string text() const;
};

/// Lanza std::runtime_error con un mensaje para el usuario si en la imagen no se
/// distingue un objeto, si el modelo no tiene caras o si se interrumpe.
Report compare(const Picture& reference, const Geometry& model, const Options& options = {}, std::stop_token stop = {});

struct Target {
    Picture picture;
    View view = View::Front;
};
struct FitOptions {
    double seconds = 20;  ///< Como mucho.
    Cut cut = Cut::Auto;
};
struct FitResult {
    std::string parts;            ///< El texto con sus números cambiados.
    double before = 0, after = 0; ///< Silueta media de todas las vistas.
    int tries = 0;
    std::vector<std::string> changes;  ///< «Renglón 3: 0,4 → 0,37».
};
/// Ajusta los números de un texto de «Objeto por piezas» para que su silueta se parezca
/// a la de las imágenes. No cambia las formas, los materiales ni los ceros, y los números
/// iguales de un mismo eje se mueven juntos, para que lo que se toca se siga tocando y lo
/// simétrico siga siéndolo. El alto del objeto y dónde se apoya no cambian.
/// Lanza std::runtime_error; si se interrumpe, devuelve lo mejor que haya encontrado.
FitResult fit(const std::string& parts, std::span<const Target> targets, const FitOptions& options = {}, std::stop_token stop = {},
              const std::function<void(double)>& progress = {});

}  // namespace ff::likeness
