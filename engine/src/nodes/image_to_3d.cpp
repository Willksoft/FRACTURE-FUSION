// De una o varias fotos de un objeto, el objeto.
#include "image3d/shape.h"
#include "nodes/nodes.h"

namespace ff::nodes {
namespace {

using namespace image3d;

Geometry imageTo3d(CookContext& c) {
    if (c.getString("front").empty()) throw CookError("Elige la foto de frente: un objeto entero, visto a su altura y, si puede ser, sobre un fondo liso");
    const std::string& background = c.getString("remove_background");
    const Cut cut = background == "yes" ? Cut::Ai : background == "no" ? Cut::Ready : Cut::Auto;
    const auto warn = [&](std::string text) { c.warn(std::move(text)); };
    const auto photo = [&](const char* param, const char* what) -> std::optional<Cutout> {
        if (c.getString(param).empty()) return {};
        c.checkCancelled();
        return cutOut(loadPicture(c.getPath(param)), cut, what, c.stopToken(), warn);
    };
    try {
        Views views{*photo("front", "La foto de frente"), photo("side", "La foto de lado"), photo("back", "La foto de atrás"), photo("top", "La foto de arriba")};
        if (views.side && c.getString("side_front") == "right") views.side = views.side->mirrored();
        ShapeOptions s;
        const std::string& symmetric = c.getString("symmetric");
        s.symmetric = symmetric == "yes" ? 1 : symmetric == "no" ? 0 : -1;
        s.height = float(c.getFloat("height"));
        s.thickness = float(c.getFloat("thickness"));
        s.roundness = float(c.getFloat("roundness"));
        s.detail = c.getInt("detail");
        // Una pared creíble para su tamaño, si no se dice otra.
        const auto wall = float(c.getFloat("wall"));
        if (c.getBool("hollow")) s.hollow = wall > 0 ? wall : 0.045f * s.height * std::min(1.f, views.front.objectWidth() / float(views.front.objectHeight()));
        std::optional<Vec3> lining;
        if (!views.side && !views.top && !views.back && s.symmetric != 0 && s.roundness > 0.45f)
            if (auto straight = upright(views.front)) views.front = std::move(straight->photo), lining = straight->lining;
        ShapeInfo info;
        Geometry g = shapeFrom(views, s, c.stopToken(), warn, &info);
        if (!info.turned && !views.side && !views.top) c.warn("Con una sola foto, el fondo de un objeto que no es redondo se inventa. Añade la de lado para que se parezca");
        paintFrom(g, views, float(c.getFloat("roughness")), c.stopToken(), info.turned, s.hollow > 0, lining);
        c.checkCancelled();
        const Vec3 at = c.getVec3("position");
        const Eigen::Matrix3f turn = Eigen::AngleAxisf(float(c.getFloat("turn") * kPi / 180), Vec3::UnitY()).toRotationMatrix();
        const auto size = float(c.getFloat("size"));
        for (Vec3& v : g.editPositions()) v = at + turn * (v * size);
        return g;
    } catch (const CookError&) {
        throw;
    } catch (const std::runtime_error& e) {
        c.checkCancelled();
        throw CookError(e.what());
    }
}

}  // namespace

void registerImageTo3d(Registry& registry) {
    registry.add({.id = "image_to_3d", .label = "De imagen a 3D", .category = category::cinema,
                  .description = "Hace un objeto a partir de su foto, o de varias desde distintos lados. Mide las siluetas, deduce el volumen y le pone los colores de las fotos. "
                                 "Se calcula en este equipo, sin internet.",
                  .inputs = {},
                  .params = {ParamSpec::imageFile("front", "Foto de frente").tip("Un solo objeto, entero, fotografiado a su altura y desde lejos (con zoom), sobre un fondo liso."),
                             ParamSpec::imageFile("side", "Foto de lado").tip("Con ella el fondo se mide en vez de deducirse."),
                             ParamSpec::imageFile("back", "Foto de atrás"), ParamSpec::imageFile("top", "Foto desde arriba").tip("Con el frente del objeto hacia abajo."),
                             ParamSpec::choice("side_front", "En la de lado, el frente mira a la", {{"left", "Izquierda"}, {"right", "Derecha"}}),
                             ParamSpec::real("height", "Alto (metros)", 1, 0.05, 3).limits(0.001, 1000),
                             ParamSpec::choice("symmetric", "Izquierda y derecha iguales", {{"auto", "Automático"}, {"yes", "Sí"}, {"no", "No"}}),
                             ParamSpec::real("thickness", "Fondo", 1, 0.1, 2).limits(0.01, 20).tip("Si solo hay foto de frente. 1: el que pide la forma, como si fuera redonda. Con foto de lado no se usa."),
                             ParamSpec::real("roundness", "Redondez", 1, 0, 1).limits(0, 1).tip("1: redondo, como un jarrón. 0: con cantos, como un armario o un teléfono."),
                             ParamSpec::boolean("hollow", "Vacío por dentro", false).tip("Para tazas, jarrones, vasos y cuencos: lo abre por arriba."),
                             ParamSpec::real("wall", "Grueso de la pared (metros)", 0, 0, 0.1).limits(0, 10).tip("Si está vacío por dentro. 0: el que pide su tamaño."),
                             ParamSpec::integer("detail", "Detalle", 160, 64, 256).limits(24, 400).tip("Cubos en el lado más largo. El doble tarda y ocupa unas cuatro veces más."),
                             ParamSpec::choice("remove_background", "Quitar el fondo", {{"auto", "Automático"}, {"yes", "Siempre con la IA"}, {"no", "Ya viene recortada"}}),
                             ParamSpec::real("roughness", "Rugosidad", 0.5, 0, 1).limits(0, 1), ParamSpec::vector("position", "Posición", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::real("turn", "Giro (grados)", 0, -180, 180), ParamSpec::real("size", "Tamaño", 1, 0.1, 3).limits(0.0001, 1000)},
                  .cook = imageTo3d,
                  .externalKey = [](const CookContext& c) { return filesKey(c, {"front", "side", "back", "top"}); }});
}

}  // namespace ff::nodes
