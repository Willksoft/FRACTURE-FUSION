#include "ff/look.h"

#include <cmath>

namespace ff {
namespace {

constexpr std::string_view kOwn = "material", kRoughness = "roughness", kMetal = "metal", kEmission = "emission", kGlass = "glass";

/// Un valor imposible, como la división por cero de un código, cuenta como el mínimo.
float valueOr(const std::vector<float>* column, size_t row, float other, float most = 1) {
    if (!column) return other;
    const float v = (*column)[row];
    return v > 0 ? std::min(v, most) : 0;
}

}  // namespace

double pieceSpread(int32_t piece) { return std::fmod(piece * 0.6180339887498949 + 0.05, 1.0); }

Materials::Columns::Columns(const AttributeTable& t)
    : own(t.find<int32_t>(kOwn)), color(t.find<Vec3>(attr::color)), roughness(t.find<float>(kRoughness)),
      metal(t.find<float>(kMetal)), emission(t.find<float>(kEmission)), glass(t.find<float>(kGlass)) {}

bool Materials::Columns::read(size_t row, Material& out) const {
    if (!own || !(*own)[row]) return false;
    if (color) out.color = (*color)[row].cwiseMax(0.f).cwiseMin(1.f);
    out.roughness = valueOr(roughness, row, out.roughness);
    out.metal = valueOr(metal, row, 0);
    out.emission = valueOr(emission, row, 0, 1e5f);
    out.glass = valueOr(glass, row, 0);
    return true;
}

Materials::Materials(const Geometry& g)
    : prims_(g.prims), points_(g.points), piece_(g.prims.find<int32_t>(attr::piece)),
      inside_(g.prims.find<int32_t>(attr::inside)), age_(g.points.find<float>(attr::age)) {}

Material Materials::prim(size_t i) const {
    Material m;
    if (prims_.read(i, m)) return m;
    const int32_t piece = piece_ ? (*piece_)[i] : -1;
    // Una variación leve de brillo ayuda a distinguir piezas contiguas.
    const auto shade = piece < 0 ? 1.f : float(0.94 + 0.12 * pieceSpread(piece));
    m.color = (inside_ && (*inside_)[i] ? Vec3(0.93f, 0.46f, 0.16f) : m.color) * shade;
    return m;
}

Material Materials::point(size_t i) const {
    Material m;
    if (points_.read(i, m)) return m;
    if (points_.color) m.color = (*points_.color)[i].cwiseMax(0.f).cwiseMin(1.f);
    else if (age_) m.color = Vec3(0.95f, 0.80f, 0.62f) - Vec3(0.40f, 0.36f, 0.20f) * (*age_)[i];  // nacen claras y se apagan
    else m.color = Vec3(1, 150 / 255.f, 64 / 255.f);
    return m;
}

void setMaterial(Geometry& g, const Material& m, std::string_view where) {
    const bool faces = g.primCount() > 0;
    const std::vector<int32_t> inside = [&] {
        const auto* column = g.prims.find<int32_t>(attr::inside);
        return faces && column ? *column : std::vector<int32_t>(g.primCount(), 0);
    }();
    std::vector<uint8_t> loose(g.pointCount(), 1);
    for (int32_t v : g.vertices()) loose[size_t(v)] = 0;
    const auto apply = [&](AttributeTable& table, const auto& chosen) {
        auto& own = table.edit<int32_t>(kOwn);
        auto& color = table.edit<Vec3>(attr::color);
        auto &roughness = table.edit<float>(kRoughness), &metal = table.edit<float>(kMetal),
             &emission = table.edit<float>(kEmission), &glass = table.edit<float>(kGlass);
        for (size_t i = 0; i < table.size(); ++i) {
            if (!chosen(i)) continue;
            own[i] = 1;
            color[i] = m.color;
            roughness[i] = m.roughness;
            metal[i] = m.metal;
            emission[i] = m.emission;
            glass[i] = m.glass;
        }
    };
    if (faces) apply(g.prims, [&](size_t i) { return where == "all" || (where == "cuts") == (inside[i] != 0); });
    if (where != "cuts" && std::find(loose.begin(), loose.end(), 1) != loose.end())
        apply(g.points, [&](size_t i) { return loose[i] != 0; });
}

namespace {

/// Recorre los valores con su nombre, para guardarlos y leerlos con el mismo código.
template <class Settings, class Fn>
void eachValue(Settings& s, const Fn& fn) {
    fn("scene_camera", s.camera), fn("scene_target", s.target), fn("scene_fov", s.fov), fn("scene_aperture", s.aperture);
    fn("scene_sun", s.sun), fn("scene_sun_height", s.sunHeight), fn("scene_sun_turn", s.sunTurn), fn("scene_sun_size", s.sunSize);
    fn("scene_sun_color", s.sunColor), fn("scene_sky", s.sky), fn("scene_sky_color", s.skyColor);
    fn("scene_ground_height", s.groundHeight), fn("scene_ground_color", s.groundColor), fn("scene_exposure", s.exposure);
}

}  // namespace

void SceneSettings::store(Geometry& g) const {
    g.detail.resize(1);
    g.detail.edit<int32_t>("scene_flags")[0] = 1 | hasCamera << 1 | ground << 2 | autoGround << 3;
    eachValue(*this, [&](const char* name, const auto& value) {
        g.detail.edit<std::remove_cvref_t<decltype(value)>>(name)[0] = value;
    });
}

SceneSettings SceneSettings::of(const Geometry& g) {
    SceneSettings s;
    const auto* flags = g.detail.find<int32_t>("scene_flags");
    if (!flags || flags->empty()) return s;
    s.hasCamera = (*flags)[0] & 2;
    s.ground = (*flags)[0] & 4;
    s.autoGround = (*flags)[0] & 8;
    eachValue(s, [&](const char* name, auto& value) {
        if (const auto* column = g.detail.find<std::remove_reference_t<decltype(value)>>(name)) value = (*column)[0];
    });
    return s;
}

}  // namespace ff
