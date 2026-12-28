// FBX: el formato de Maya, 3ds Max, Mixamo y la mayoría de tiendas de modelos.
#include "formats/formats.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/texture.h"

#include <ufbx.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace ff::formats {
namespace {

struct SceneCloser {
    void operator()(ufbx_scene* s) const { ufbx_free_scene(s); }
};
using Scene = std::unique_ptr<ufbx_scene, SceneCloser>;

constexpr size_t kMostMemory = size_t(4) << 30;
constexpr size_t kMostPoints = 200'000'000;

[[noreturn]] void fail(const ufbx_error& error) {
    if (error.type == UFBX_ERROR_UNRECOGNIZED_FILE_FORMAT) throw CookError("El archivo no es un FBX");
    if (error.type == UFBX_ERROR_UNSUPPORTED_VERSION) throw CookError("Es un FBX demasiado antiguo. Guárdalo otra vez en la versión 2011 o posterior");
    throw CookError("El archivo FBX está dañado (" + std::string(error.description.data, error.description.length) + ")");
}

std::string text(const ufbx_string& s) { return {s.data, s.length}; }

/// Llama a `fn(objeto, malla)` con cada malla visible, siempre en el mismo orden.
template <class F>
void eachMesh(const ufbx_scene& scene, F&& fn) {
    for (const ufbx_node* n : scene.nodes)
        if (n->mesh && n->visible) fn(*n, *n->mesh);
}

/// Puntos de todas las mallas, tal como están en la escena.
std::vector<Vec3> pointsOf(const ufbx_scene& scene) {
    std::vector<Vec3> out;
    eachMesh(scene, [&](const ufbx_node& n, const ufbx_mesh& m) {
        const bool skinned = m.skinned_position.exists && m.skinned_position.values.count >= m.num_vertices;
        for (size_t i = 0; i < m.num_vertices; ++i) {
            ufbx_vec3 p = skinned ? m.skinned_position.values.data[i] : m.vertices.data[i];
            if (!skinned || m.skinned_is_local) p = ufbx_transform_position(&n.geometry_to_world, p);
            out.emplace_back(float(p.x), float(p.y), float(p.z));
        }
    });
    return out;
}

struct FbxRig : Rig {
    Scene scene;
    size_t pointCount = 0;

    std::vector<Vec3> pose(size_t clip, double seconds) const override {
        if (clip >= scene->anim_stacks.count) return pointsOf(*scene);
        const ufbx_anim_stack& stack = *scene->anim_stacks.data[clip];
        ufbx_evaluate_opts options = {};
        options.evaluate_skinning = true;
        ufbx_error error;
        const Scene posed(ufbx_evaluate_scene(scene.get(), stack.anim, stack.time_begin + seconds, &options, &error));
        if (!posed) fail(error);
        std::vector<Vec3> out = pointsOf(*posed);
        // Un objeto que aparece o desaparece cambiaría el número de puntos.
        if (out.size() == pointCount) return out;
        return pointsOf(*scene);
    }
};

class Reader {
public:
    Reader(const ufbx_scene& scene, std::filesystem::path folder, const ImportOptions& options, Parts& out)
        : scene_(scene), folder_(std::move(folder)), options_(options), out_(out) {}

    void read() {
        for (const ufbx_material* m : scene_.materials) out_.materials.push_back(material(*m));
        out_.positions = pointsOf(scene_);
        size_t base = 0;
        eachMesh(scene_, [&](const ufbx_node& n, const ufbx_mesh& mesh) {
            // Una escala negativa da la vuelta a las caras.
            const bool mirrored = ufbx_matrix_determinant(&n.geometry_to_world) < 0;
            for (size_t f = 0; f < mesh.faces.count; ++f) {
                const ufbx_face face = mesh.faces.data[f];
                if (face.num_indices < 3) continue;
                for (uint32_t k = 0; k < face.num_indices; ++k) {
                    const size_t corner = face.index_begin + (mirrored ? face.num_indices - 1 - k : k);
                    out_.vertices.push_back(int32_t(base + mesh.vertex_indices.data[corner]));
                    Vec2 uv = kNoUv;
                    if (mesh.vertex_uv.exists) {
                        const ufbx_vec2 v = ufbx_get_vertex_vec2(&mesh.vertex_uv, corner);
                        uv = Vec2(float(v.x), float(v.y));
                    }
                    out_.uvs.push_back(uv);
                }
                int32_t id = -1;
                if (f < mesh.face_material.count) {
                    // Cada copia de un objeto puede llevar materiales distintos.
                    const auto& list = n.materials.count ? n.materials : mesh.materials;
                    const uint32_t m = mesh.face_material.data[f];
                    if (m < list.count && list.data[m]) id = int32_t(list.data[m]->typed_id);
                }
                out_.closeFace(id);
            }
            base += mesh.num_vertices;
        });
    }

private:
    int32_t image(const ufbx_material_map& map) {
        const ufbx_texture* t = map.texture;
        if (!t || (map.has_value && !map.texture_enabled)) return 0;
        if (t->type != UFBX_TEXTURE_FILE && t->file_textures.count) t = t->file_textures.data[0];
        if (const auto it = images_.find(t->element_id); it != images_.end()) return it->second;
        int32_t& id = images_[t->element_id];
        try {
            if (t->content.size) return id = textures::add(std::string(static_cast<const char*>(t->content.data), t->content.size), text(t->name));
            // El archivo suele apuntar a carpetas de otro equipo: se busca también al lado.
            std::string relative = text(t->relative_filename);
            std::replace(relative.begin(), relative.end(), '\\', '/');
            const std::filesystem::path name = fromUtf8(relative);
            std::filesystem::path chosen = folder_ / name;
            std::error_code error;
            for (const auto& file : {folder_ / name, folder_ / name.filename(), folder_ / "textures" / name.filename()})
                if (!name.empty() && std::filesystem::is_regular_file(file, error)) {
                    chosen = file;
                    break;
                }
            needs(options_, chosen);
            return id = textures::add(chosen);
        } catch (const std::runtime_error& e) {
            warn(options_, e.what());
        }
        return 0;
    }

    static float real(const ufbx_material_map& map, float other) {
        return map.has_value && std::isfinite(map.value_real) ? float(map.value_real) : other;
    }
    static Vec3 color(const ufbx_material_map& map, const ufbx_material_map& factor, const Vec3& other) {
        if (!map.has_value) return other;
        return (Vec3(float(map.value_vec3.x), float(map.value_vec3.y), float(map.value_vec3.z)) * real(factor, 1)).cwiseMax(0.f);
    }

    Material material(const ufbx_material& from) {
        const auto& p = from.pbr;
        Material m;
        m.texture = image(p.base_color);
        // Con una imagen, el color que trae el archivo suele ser un resto sin usar.
        m.color = m.texture ? Vec3(Vec3::Ones()) : Vec3(toDisplay(color(p.base_color, p.base_factor, Vec3::Constant(0.5f))).cwiseMin(1.f));
        m.roughTexture = image(p.roughness);
        m.roughness = m.roughTexture ? 1 : std::clamp(real(p.roughness, 0.6f), 0.f, 1.f);
        m.metal = std::clamp(real(p.metalness, 0), 0.f, 1.f);
        const Vec3 light = color(p.emission_color, p.emission_factor, Vec3::Zero());
        if (light.maxCoeff() > 0) {
            const float most = toLinear(m.color).maxCoeff();
            m.emission = light.maxCoeff() / (most > 0.001f ? most : 1);
            if (!(most > 0.001f)) m.color = toDisplay(light / light.maxCoeff());
        }
        m.glass = std::clamp(std::max(real(p.transmission_factor, 0), 1 - real(p.opacity, 1)), 0.f, 1.f);
        if ((m.normalTexture = image(p.normal_map)) && !textures::isNormalMap(m.normalTexture)) {
            // Muchos programas ponen aquí una imagen de relieve en gris.
            m.bumpTexture = std::exchange(m.normalTexture, 0);
            m.bump = 0.01f;
        }
        return m;
    }

    const ufbx_scene& scene_;
    std::filesystem::path folder_;
    const ImportOptions& options_;
    Parts& out_;
    std::map<uint32_t, int32_t> images_;
};

}  // namespace

std::unique_ptr<Rig> fbxRig(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts) {
    ufbx_load_opts load = {};
    load.temp_allocator.memory_limit = load.result_allocator.memory_limit = kMostMemory;
    load.target_axes = ufbx_axes_right_handed_y_up;
    load.target_unit_meters = 1;
    load.evaluate_skinning = true;
    load.generate_missing_normals = false;
    const std::string name = toUtf8(path);
    load.filename = {name.data(), name.size()};
    ufbx_error error;
    auto rig = std::make_unique<FbxRig>();
    rig->scene.reset(ufbx_load_memory(bytes.data(), bytes.size(), &load, &error));
    if (!rig->scene) fail(error);
    eachMesh(*rig->scene, [&](const ufbx_node&, const ufbx_mesh& m) { rig->pointCount += m.num_vertices; });
    if (rig->pointCount == 0) throw CookError("El archivo no tiene ninguna malla");
    if (rig->pointCount > kMostPoints) throw CookError("El archivo tiene demasiados puntos");
    Reader(*rig->scene, path.parent_path(), options, parts).read();
    for (const ufbx_anim_stack* s : rig->scene->anim_stacks) {
        double end = s->time_end;
        // Algunos archivos no dicen cuánto dura: hasta la última clave.
        if (!(end > s->time_begin))
            for (const ufbx_anim_curve* c : rig->scene->anim_curves)
                if (c->keyframes.count) end = std::max(end, c->keyframes.data[c->keyframes.count - 1].time);
        rig->clips.push_back({text(s->name), std::isfinite(end - s->time_begin) ? std::max(end - s->time_begin, 0.) : 0.});
    }
    return rig;
}

Parts readFbx(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options) {
    Parts parts;
    fbxRig(bytes, path, options, parts);
    return parts;
}

}  // namespace ff::formats
