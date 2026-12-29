// Luces, materiales y muebles de Poly Haven ya descargados. Estos nodos nunca
// usan internet: si falta algo, lo dicen y siguen sin ello.
#include "ff/library.h"

#include "ff/files.h"
#include "ff/look.h"
#include "ff/mesh_io.h"
#include "ff/mesh_ops.h"
#include "ff/texture.h"
#include "hash.h"
#include "nodes/nodes.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace ff::nodes {
namespace {

std::string trimmed(const std::string& text) {
    const size_t from = text.find_first_not_of(" \t\r\n"), to = text.find_last_not_of(" \t\r\n");
    return from == std::string::npos ? std::string() : text.substr(from, to - from + 1);
}

/// Archivo principal de lo elegido, o vacío con un aviso.
std::filesystem::path found(CookContext& c, const char* kind) {
    const std::string id = trimmed(c.getString("asset"));
    if (id.empty()) {
        c.warn("Escribe qué quieres poner. La lista está en «ffusion-cli download» y en polyhaven.com");
        return {};
    }
    auto file = library::installed(kind, id);
    if (file.empty()) c.warn("«" + id + "» no está descargado, y se sigue sin ello. Descárgalo desde la biblioteca o con: ffusion-cli download " + std::string(kind) + " " + id);
    return file;
}

/// Lo descargado puede llegar, o borrarse, mientras el proyecto está abierto.
std::function<uint64_t(const CookContext&)> keyOf(const char* kind) {
    return [kind](const CookContext& c) {
        const auto file = library::installed(kind, trimmed(c.getString("asset")));
        return file.empty() ? uint64_t(0) : stampOf(file);
    };
}

std::string examples(const char* kind) {
    std::string out;
    int count = 0;
    for (const auto& a : library::catalog())
        if (a.kind == kind && count++ < 5) out += (out.empty() ? "" : ", ") + a.id + " (" + a.name + ")";
    return out;
}

Geometry light(CookContext& c) {
    Geometry g = c.input(0);
    const auto file = found(c, "luz");
    if (file.empty()) return g;
    SceneSettings scene = SceneSettings::of(g);
    try {
        scene.environment = textures::add(file);
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
    scene.environmentTurn = float(c.getFloat("turn"));
    scene.sky = float(c.getFloat("strength"));
    scene.sun = 0;  // el sol ya sale en la fotografía
    scene.store(g);
    return g;
}

Geometry material(CookContext& c) {
    Geometry g = c.input(0);
    const auto file = found(c, "material");
    if (file.empty()) return g;
    const auto folder = file.parent_path();
    double width = c.getFloat("size"), height = width;
    if (!(width > 0)) {
        width = height = 1;
        try {
            const auto info = nlohmann::json::parse(readFile(folder / "origen.json"));
            const double w = info.at("size").at(0).get<double>(), h = info.at("size").at(1).get<double>();
            if (w > 0.01 && h > 0.01 && w < 1000 && h < 1000) width = w, height = h;
        } catch (const std::exception&) {
        }
    }
    Material m;
    m.color = Vec3::Ones();
    m.roughness = 0.6f;
    std::error_code error;
    const auto image = [&](const char* name) {
        const auto path = folder / name;
        return std::filesystem::exists(path, error) ? textures::add(path) : 0;
    };
    try {
        m.texture = image("color.jpg");
        if ((m.roughTexture = image("rugosidad.jpg"))) m.roughness = 1;
        m.normalTexture = image("normales.jpg");
        if (const auto metal = textures::get(image("metal.jpg"))) {
            // El metal es un valor por cara: se toma la media.
            double sum = 0;
            const auto& rgba = metal->image().rgba;
            for (size_t i = 0; i < rgba.size(); i += 4) sum += rgba[i];
            m.metal = float(sum / 255 / (double(rgba.size()) / 4));
        }
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
    ProjectionOptions projection;
    projection.width = float(width);
    projection.height = float(height);
    projectTexture(g, projection);
    setMaterial(g, m, "all");
    return g;
}

Geometry model(CookContext& c) {
    const auto file = found(c, "mueble");
    if (file.empty()) return {};
    std::vector<std::string> warnings;
    Geometry g = loadMesh(file, {.weld = true, .warnings = &warnings});
    for (auto& w : warnings) c.warn(std::move(w));
    const Bounds box = g.bounds();
    if (!box.valid()) return g;
    // El punto elegido es el centro de lo que apoya.
    const Vec3 base(box.center().x(), box.min.y(), box.center().z()), place = c.getVec3("position");
    const auto size = float(c.getFloat("size")), turn = float(c.getFloat("turn") * kPi / 180);
    const Eigen::Matrix3f spin = Eigen::AngleAxisf(turn, Vec3::UnitY()).toRotationMatrix() * size;
    for (Vec3& p : g.editPositions()) p = spin * (p - base) + place;
    return g;
}

}  // namespace

void registerLibrary(Registry& registry) {
    registry.add({.id = "library_model", .label = "Mueble u objeto", .category = category::cinema,
                  .description = "Un mueble, una planta o un objeto fotografiado de verdad, de Poly Haven. Se descarga una vez y ya no hace falta internet.",
                  .inputs = {},
                  .params = {ParamSpec::text("asset", "Cuál", "sofa_02").tip("El identificador de polyhaven.com. Por ejemplo: " + examples("mueble") + "."),
                             ParamSpec::vector("position", "Dónde apoya", Vec3(0, 0, 0), -10, 10),
                             ParamSpec::real("turn", "Giro (grados)", 0, -180, 180),
                             ParamSpec::real("size", "Tamaño (1 = el real)", 1, 0.1, 3).limits(0.001, 1000)},
                  .cook = model, .externalKey = keyOf("mueble")});
    registry.add({.id = "library_material", .label = "Material de fotografía", .category = category::cinema,
                  .description = "Cubre el objeto con una madera, una pared, un suelo o una tela de verdad, de Poly Haven.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::text("asset", "Cuál", "herringbone_parquet").tip("El identificador de polyhaven.com. Por ejemplo: " + examples("material") + "."),
                             ParamSpec::real("size", "Metros que ocupa la foto (0: los reales)", 0, 0, 10).limits(0, 1000)},
                  .cook = material, .externalKey = keyOf("material")});
    registry.add({.id = "library_light", .label = "Luz de un lugar", .category = category::cinema,
                  .description = "Ilumina la escena con la fotografía de 360° de un lugar real, de Poly Haven, que se ve también al fondo y en los reflejos. Va después de «Escena» o en su lugar.",
                  .inputs = {{"Geometría"}},
                  .params = {ParamSpec::text("asset", "Cuál", "lebombo").tip("El identificador de polyhaven.com. Por ejemplo: " + examples("luz") + "."),
                             ParamSpec::real("turn", "Giro (grados)", 0, -180, 180),
                             ParamSpec::real("strength", "Fuerza de la luz", 1, 0, 4).limits(0, 1e4)},
                  .cook = light, .externalKey = keyOf("luz")});
}

}  // namespace ff::nodes
