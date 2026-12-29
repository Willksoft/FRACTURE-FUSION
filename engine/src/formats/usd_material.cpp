// Materiales de USD: UsdPreviewSurface y las imágenes que usa.
#include "formats/usd_material.h"

#include "ff/files.h"
#include "ff/texture.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ff::formats::usd {
namespace {

std::string numbers(const std::array<float, 4>& v) {
    std::string out;
    for (float x : v) out += std::to_string(x) + " ";
    return out;
}
Vec3 colorOf(const Value& v) {
    const Vec3 c = v.size() >= 3 ? Vec3(float(v.number(0)), float(v.number(1)), float(v.number(2))) : Vec3(Vec3::Constant(float(v.number(0))));
    return c.allFinite() ? Vec3(c.cwiseMax(0.f)) : Vec3(Vec3::Zero());
}
float light(uint8_t v) { return std::pow(float(v) / 255, 2.2f); }
uint8_t byteOf(float v) { return uint8_t(std::lround(255 * std::clamp(v, 0.f, 1.f))); }

}  // namespace

const Look* Looks::of(const std::string& path) {
    if (const auto it = known_.find(path); it != known_.end()) return it->second ? &*it->second : nullptr;
    auto& out = known_[path];
    const PrimPtr prim = stage_.find(path);
    if (!prim) stage_.warn("No se encuentra el material «" + path + "»");
    else out = read(prim);
    return out ? &*out : nullptr;
}

/// Sigue las conexiones hasta un valor o hasta un nodo que calcula algo.
Looks::Input Looks::input(PrimPtr prim, std::string name, Look& look) {
    Input out;
    for (int step = 0; step < 50 && prim; ++step) {
        const auto from = prim->targets(name);
        PrimPtr next;
        std::string output;
        if (!from.empty())
            if (const size_t dot = from[0].find('.'); dot != std::string::npos) {
                next = stage_.find(from[0].substr(0, dot));
                output = from[0].substr(dot + 1);
            }
        if (!next) {
            out.attr = prim->attr(name);
            out.value = out.attr.at(time_);
            look.animated |= out.attr.animated();
            return out;
        }
        if (next->type == "Shader" && output.starts_with("outputs:")) {
            out.shader = next;
            out.output = output.substr(8);
            return out;
        }
        prim = next;
        name = output;
    }
    return out;
}

std::optional<Look> Looks::read(const PrimPtr& material) {
    Look look;
    Input surface = input(material, "outputs:surface", look);
    if (!surface.shader || surface.shader->token("info:id", time_) != "UsdPreviewSurface") {
        // Otros programas añaden su propio material además del que entienden todos.
        PrimPtr found;
        for (const auto& name : material->childNames())
            if (const auto c = stage_.child(material, name); !found && c && c->type == "Shader" && c->token("info:id", time_) == "UsdPreviewSurface") found = c;
        if (!found) {
            stage_.warn("El material «" + material->name() + "» es de una clase que no se puede leer; se deja el normal");
            return std::nullopt;
        }
        surface.shader = found;
    }
    const PrimPtr& shader = surface.shader;
    const auto get = [&](const char* name) { return input(shader, std::string("inputs:") + name, look); };
    const auto real = [&](const Input& in, float other) { return in.value && std::isfinite(in.value->number(0)) ? float(in.value->number(0)) : other; };
    Material& m = look.material;

    Vec3 base = Vec3::Constant(0.18f);
    const Input diffuse = get("diffuseColor");
    if (diffuse.value) base = colorOf(*diffuse.value);
    else if (diffuse.shader && diffuse.shader->token("info:id", time_).starts_with("UsdPrimvarReader")) {
        look.color = "displayColor";
        if (const auto v = input(diffuse.shader, "inputs:varname", look); v.value) look.color = v.value->text();
        base = Vec3::Ones();
    }
    std::optional<Picture> colorPicture = picture(diffuse, look);
    if (colorPicture) {
        const Picture original = *colorPicture;
        m.texture = adapted(*colorPicture, Use::Color);
        if (m.texture) base = Vec3(colorPicture->scale[0], colorPicture->scale[1], colorPicture->scale[2]);
        colorPicture = original;
    }

    const auto level = [&](const char* name, float other, int32_t* image) {
        const Input in = get(name);
        auto p = picture(in, look);
        if (!p) return real(in, other);
        if (image && (*image = adapted(*p, Use::Level))) return p->scale[0];
        // Aquí es un valor para toda la cara: se toma la media.
        const auto mean = average(*p);
        return mean ? (*mean)[p->channel < 0 ? 0 : p->channel] : other;
    };
    m.roughness = std::clamp(level("roughness", 0.5f, &m.roughTexture), 0.f, 1.f);
    m.metal = std::clamp(level("metallic", 0, nullptr), 0.f, 1.f);
    if (real(get("useSpecularWorkflow"), 0) != 0) stage_.warn("El material «" + material->name() + "» usa un color de brillo, que se ignora");

    const float cut = real(get("opacityThreshold"), 0);
    const Input opacity = get("opacity");
    if (cut > 0) {
        if (opacity.shader) stage_.warn("El material «" + material->name() + "» recorta la superficie con una imagen, y eso no se puede leer");
    } else m.glass = std::clamp(1 - level("opacity", 1, nullptr), 0.f, 1.f);

    const Input glow = get("emissiveColor");
    Vec3 shine = glow.value ? colorOf(*glow.value) : Vec3(Vec3::Zero());
    if (auto p = picture(glow, look)) {
        const bool same = colorPicture && !(colorPicture->place < p->place) && !(p->place < colorPicture->place);
        const Vec3 scale(p->scale[0], p->scale[1], p->scale[2]);
        if (same) shine = scale.cwiseMax(0.f);
        else if (!m.texture && base.maxCoeff() < 0.05f && scale.maxCoeff() > 0) {
            // No tiene más color que el de su luz.
            m.texture = plain(p->place);
            base = shine = scale;
        } else if (const auto mean = average(*p)) {
            shine = mean->head<3>().cwiseMax(0.f);
            if (shine.maxCoeff() > 0) stage_.warn("El material «" + material->name() + "» da luz según una imagen; se usa la media");
        }
    }
    const float most = base.maxCoeff();
    if (shine.maxCoeff() > 0) {
        m.emission = shine.maxCoeff() / (most > 0.001f ? most : 1);
        if (!(most > 0.001f)) base = shine / shine.maxCoeff();
    }
    m.color = toDisplay(base).cwiseMin(1.f);

    if (const auto p = picture(get("normal"), look)) m.normalTexture = normals(*p, m.normalAmount);
    if (m.normalTexture && !textures::isNormalMap(m.normalTexture)) {
        // Algunos programas ponen aquí una imagen de relieve en gris.
        m.bumpTexture = std::exchange(m.normalTexture, 0);
        m.normalAmount = 1;
        m.bump = 0.01f;
    }
    if (get("displacement").shader) stage_.warn("El material «" + material->name() + "» mueve la superficie con una imagen, y eso no se puede leer");
    look.mapped = m.usesImages();
    return look;
}

std::optional<Looks::Picture> Looks::picture(const Input& in, Look& look) {
    if (!in.shader) return std::nullopt;
    const std::string id = in.shader->token("info:id", time_);
    if (id.starts_with("UsdPrimvarReader")) return std::nullopt;
    if (id != "UsdUVTexture") {
        stage_.warn("Un material usa un nodo «" + id + "», que no se puede leer");
        return std::nullopt;
    }
    const auto place = file(input(in.shader, "inputs:file", look));
    if (!place) return std::nullopt;
    Picture p;
    p.place = *place;
    p.output = in.output;
    p.channel = in.output == "r" ? 0 : in.output == "g" ? 1 : in.output == "b" ? 2 : in.output == "a" ? 3 : -1;
    const auto four = [&](const char* name, std::array<float, 4>& to) {
        if (const auto v = input(in.shader, name, look); v.value && v.value->size() >= 4)
            for (size_t k = 0; k < 4; ++k)
                if (const double x = v.value->number(k); std::isfinite(x)) to[k] = float(x);
    };
    four("inputs:scale", p.scale);
    four("inputs:bias", p.bias);
    if (const auto v = input(in.shader, "inputs:sourceColorSpace", look); v.value) p.space = v.value->text();
    for (const char* name : {"inputs:wrapS", "inputs:wrapT"})
        if (const auto v = input(in.shader, name, look); v.value && v.value->text() != "repeat" && v.value->text() != "useMetadata") look.wraps = false;
    coordinates(in.shader, look);
    return p;
}

void Looks::coordinates(const PrimPtr& shader, Look& look) {
    Eigen::Affine2f place = Eigen::Affine2f::Identity();
    std::string uv;
    Input from = input(shader, "inputs:st", look);
    for (int step = 0; step < 20 && from.shader; ++step) {
        const PrimPtr node = from.shader;
        const std::string id = node->token("info:id", time_);
        if (id.starts_with("UsdPrimvarReader")) {
            if (const auto v = input(node, "inputs:varname", look); v.value) uv = v.value->text();
            break;
        }
        if (id != "UsdTransform2d") {
            stage_.warn("Un material coloca sus imágenes con un nodo «" + id + "», que no se puede leer");
            break;
        }
        const auto pair = [&](const char* name, float other) {
            const auto v = input(node, name, look);
            const Vec2 out = v.value && v.value->size() >= 2 ? Vec2(float(v.value->number(0)), float(v.value->number(1))) : Vec2(Vec2::Constant(other));
            return out.allFinite() ? out : Vec2(Vec2::Constant(other));
        };
        const auto turn = input(node, "inputs:rotation", look);
        const float angle = turn.value && std::isfinite(turn.value->number(0)) ? float(turn.value->number(0) * kPi / 180) : 0.f;
        Eigen::Affine2f own = Eigen::Affine2f::Identity();
        own.translate(pair("inputs:translation", 0)).rotate(Eigen::Rotation2Df(angle)).scale(pair("inputs:scale", 1));
        place = place * own;
        from = input(node, "inputs:in", look);
    }
    // Aquí todas las imágenes comparten coordenadas: valen las de la primera.
    if (!look.mapped) {
        look.uv = uv;
        look.place = place;
        look.mapped = true;
    } else if (look.uv != uv || !look.place.isApprox(place)) stage_.warn("Un material coloca cada imagen de una forma; se usan las coordenadas de la primera");
}

std::optional<Place> Looks::file(const Input& in) {
    if (!in.value || in.value->text().empty()) return std::nullopt;
    std::string name = in.value->text();
    if (const size_t tile = name.find("<UDIM>"); tile != std::string::npos) {
        stage_.warn("Una textura está repartida en varias imágenes; solo se usa la primera");
        name.replace(tile, 6, "1001");
    }
    Place place = Files::locate(name, *in.attr.layer);
    std::error_code error;
    if (place.inner.empty() && !std::filesystem::is_regular_file(place.file, error)) {
        // La ruta puede ser de otro equipo: se busca también al lado.
        const auto folder = in.attr.layer->file.parent_path();
        for (const auto& other : {folder / place.file.filename(), folder / "textures" / place.file.filename()})
            if (std::filesystem::is_regular_file(other, error)) {
                place.file = other;
                break;
            }
    }
    return place;
}

int32_t Looks::plain(const Place& place) {
    const auto [it, isNew] = images_.try_emplace(place, 0);
    if (!isNew) return it->second;
    try {
        if (!place.inner.empty()) it->second = textures::add(std::string(stage_.files().inside(place)), place.inner);
        else {
            needs(stage_.options(), place.file);
            it->second = textures::add(place.file);
        }
    } catch (const std::runtime_error& e) {
        stage_.warn(e.what());
    }
    return it->second;
}

const Image& Looks::pixels(const Place& place) {
    if (last_.second.width == 0 || last_.first < place || place < last_.first) {
        const auto t = textures::get(plain(place));
        last_ = {place, t ? t->image() : Image{}};
    }
    return last_.second;
}

std::optional<Vec4> Looks::average(const Picture& p) {
    const Image& im = pixels(p.place);
    if (im.rgba.empty()) return std::nullopt;
    const bool linear = p.space == "raw" || (p.space != "sRGB" && p.channel >= 0);
    double sum[4] = {};
    for (size_t i = 0; i < im.rgba.size(); ++i) sum[i % 4] += linear || i % 4 == 3 ? im.rgba[i] / 255. : light(im.rgba[i]);
    Vec4 out;
    for (size_t k = 0; k < 4; ++k) out[Eigen::Index(k)] = float(sum[k] / (double(im.rgba.size()) / 4)) * p.scale[k] + p.bias[k];
    return out;
}

int32_t Looks::adapted(Picture& p, Use use) {
    const int32_t id = plain(p.place);
    if (!id) return 0;
    const bool color = use == Use::Color;
    const size_t channel = p.channel < 0 ? 0 : size_t(p.channel);
    if (!color) {
        p.scale.fill(p.scale[channel]);
        p.bias.fill(p.bias[channel]);
    } else if (p.channel >= 0) {
        p.scale = {p.scale[channel], p.scale[channel], p.scale[channel], 1};
        p.bias = {p.bias[channel], p.bias[channel], p.bias[channel], 0};
    }
    bool simple = p.space != (color ? "raw" : "sRGB");
    for (size_t k = 0; k < 3; ++k) simple = simple && p.scale[k] >= 0 && p.scale[k] <= 1.0001f && std::abs(p.bias[k]) < 1e-4f;
    if (simple && color && p.channel < 0) return id;
    const Image& from = pixels(p.place);
    if (from.rgba.empty()) return 0;
    if (simple) {
        bool gray = true;
        for (size_t i = 0; gray && i < from.rgba.size(); i += 4) gray = from.rgba[i] == from.rgba[i + channel] && from.rgba[i + 1] == from.rgba[i + channel] && from.rgba[i + 2] == from.rgba[i + channel];
        if (gray) return id;
    }
    const std::array<float, 4> scale = simple ? std::array<float, 4>{1, 1, 1, 1} : p.scale, bias = simple ? std::array<float, 4>{} : p.bias;
    const std::string how = std::to_string(p.channel) + (color ? "c" : "n") + p.space + " " + numbers(scale) + numbers(bias);
    const auto [it, isNew] = changed_.try_emplace({p.place, how}, 0);
    if (isNew) {
        Image to = from;
        // El color se guarda como se ve en pantalla; un nivel, tal cual.
        const bool linear = p.space == "raw" || (!color && p.space != "sRGB");
        for (size_t i = 0; i < to.rgba.size(); i += 4)
            for (size_t k = 0; k < 3; ++k) {
                const size_t c = color && p.channel < 0 ? k : channel;
                const uint8_t v = from.rgba[i + c];
                float x = linear || c == 3 ? float(v) / 255 : light(v);
                x = std::clamp(x * scale[k] + bias[k], 0.f, 1.f);
                to.rgba[i + k] = byteOf(color ? std::pow(x, 1 / 2.2f) : x);
            }
        it->second = textures::add(encodePng(to), toUtf8(p.place.file));
    }
    if (!simple) p.scale = {1, 1, 1, 1};
    return it->second;
}

int32_t Looks::normals(const Picture& p, float& amount) {
    const int32_t id = plain(p.place);
    // De 0..1 a -1..1 se pasa con escala 2 y -1. Otra escala cambia la fuerza.
    amount = 1;
    const bool usual = std::abs(p.bias[0]) < 1e-4f && std::abs(p.scale[0] - 1) < 1e-4f;
    if (usual) return id;
    amount = std::clamp(std::abs(p.scale[0]) / 2, 0.f, 10.f);
    for (size_t k = 0; k < 2; ++k)
        if (std::abs(p.scale[k] + 2 * p.bias[k]) > 0.02f || std::abs(std::abs(p.scale[k]) - std::abs(p.scale[0])) > 0.02f) stage_.warn("Un mapa de normales lleva una escala que no se puede leer entera");
    if (!id || (p.scale[0] >= 0 && p.scale[1] >= 0)) return id;
    const auto [it, isNew] = changed_.try_emplace({p.place, "giro" + std::to_string(p.scale[0] < 0) + std::to_string(p.scale[1] < 0)}, 0);
    if (isNew) {
        Image im = pixels(p.place);
        for (size_t i = 0; i < im.rgba.size(); i += 4)
            for (size_t k = 0; k < 2; ++k)
                if (p.scale[k] < 0) im.rgba[i + k] = uint8_t(255 - im.rgba[i + k]);
        it->second = textures::add(encodePng(im), toUtf8(p.place.file));
    }
    return it->second;
}

}  // namespace ff::formats::usd
