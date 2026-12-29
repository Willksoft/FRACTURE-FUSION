// USD: el formato de escenas de Pixar, que usan Houdini, Maya, Blender, Omniverse y Apple.
#include "formats/usd_read.h"
#include "formats/usd_material.h"
#include "formats/usd_scene.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace ff::formats {
namespace {

using namespace usd;
using Body = Scene::Body;
constexpr size_t kMostPoints = 200'000'000, kMostObjects = 2'000'000;
constexpr double kAlways = 1e300;  ///< Antes o después de cualquier fotograma.

/// Dato de una malla con su reparto: uno por punto, por cara, por esquina o para todo.
struct Primvar {
    ValuePtr values, index;
    enum class Per { All, Face, Point, Corner } per = Per::All;

    explicit operator bool() const { return values && values->count() > 0; }
    /// Elemento que toca, o -1.
    int64_t row(size_t corner, size_t point, size_t face) const {
        size_t i = per == Per::All ? 0 : per == Per::Face ? face : per == Per::Point ? point : corner;
        if (index) {
            if (i >= index->size()) return -1;
            const double k = index->number(i);
            if (!(k >= 0)) return -1;
            i = size_t(k);
        }
        return i < values->count() ? int64_t(i) : -1;
    }
};

class SceneReader {
public:
    /// `moving`: se quiere también el movimiento, y no solo lo que se ve al principio.
    SceneReader(Files& files, const ImportOptions& options, bool moving) : options_(options), stage_(files, options), moving_(moving) {}

    std::unique_ptr<Scene> read(Parts& out) {
        const Layer& root = stage_.root();
        const bool ranged = root.firstCode && root.lastCode && *root.lastCode > *root.firstCode;
        time_ = ranged || (root.firstCode && !root.lastCode) ? *root.firstCode : -kAlways;
        looks_ = std::make_unique<Looks>(stage_, time_);
        setAxes(root);
        const PrimPtr top = stage_.find("/");
        nodeOf_["/"] = addNode({});
        visitChildren(top, nodeOf_["/"], {}, 0);
        if (!moving_ && !scene_->crowds.empty()) {
            // Un reparto puede esconder algunas de sus copias.
            const auto placed = scene_->place(time_);
            std::erase_if(scene_->shapes, [&](const Scene::Shape& s) { return !placed.visible[s.shown]; });
        }
        if (scene_->shapes.empty()) throw CookError("El archivo no tiene ninguna malla");
        for (const Scene::Shape& s : scene_->shapes) scene_->pointCount += scene_->bodies[s.body].rest.size();
        if (scene_->pointCount > kMostPoints) throw CookError("El archivo tiene demasiados puntos");
        for (size_t base = 0; Scene::Shape& s : scene_->shapes) {
            s.base = base;
            base += scene_->bodies[s.body].rest.size();
        }
        if (animatedLook_ && moving_) stage_.warn("Los colores y materiales animados se quedan como en el primer fotograma");
        out_.positions = scene_->at(time_, true);
        writeFaces();
        if (out_.vertices.empty() && std::any_of(scene_->bodies.begin(), scene_->bodies.end(), [](const Body& b) { return !b.colors.empty(); })) writeColors();
        else if (!out_.vertices.empty() && loose_ && options_.weld) stage_.warn("El archivo mezcla mallas y puntos sueltos; al soldar solo quedan las mallas");
        const double rate = root.codes();
        scene_->codesPerSecond = std::isfinite(rate) && rate > 0 ? rate : 24;
        scene_->firstCode = ranged ? *root.firstCode : first_ <= last_ ? first_ : 0;
        const double last = ranged ? *root.lastCode : last_;
        if (first_ <= last_) scene_->clips.push_back({"Animación", std::max(0., (last - scene_->firstCode) / scene_->codesPerSecond)});
        out = std::move(out_);
        return std::move(scene_);
    }

private:
    // --- Escena

    void setAxes(const Layer& root) {
        double unit = 0.01;
        if (root.metersPerUnit && *root.metersPerUnit > 0) unit = *root.metersPerUnit;
        else stage_.warn("El archivo no dice en qué unidad está; se lee en centímetros, como manda USD");
        Eigen::Matrix4d& w = scene_->world;
        w.diagonal().head<3>().setConstant(unit);
        // Si se pide Z arriba, assemble() ya gira lo que salga de aquí.
        if (root.upAxis != "Z" || options_.zUp) return;
        w.row(1).swap(w.row(2));
        w.row(2) = -w.row(2);
    }

    /// Anota cuándo cambia un valor. Devuelve si cambia.
    bool track(const Attr& a) {
        if (a.spline) stage_.warn("Una animación usa curvas, que no se pueden leer. Expórtala con un valor por fotograma");
        if (!a.animated()) return false;
        const double x = a.stageTime(a.from->samples->front().time), y = a.stageTime(a.from->samples->back().time);
        first_ = std::min({first_, x, y});
        last_ = std::max({last_, x, y});
        return true;
    }

    size_t addNode(Scene::Node node) {
        if (scene_->nodes.size() >= kMostObjects) throw CookError("El archivo USD tiene demasiados objetos");
        scene_->nodes.push_back(std::move(node));
        return scene_->nodes.size() - 1;
    }

    static bool hasPlace(const Prim& p) {
        static const std::set<std::string_view> none{"", "Scope", "Material", "Shader", "NodeGraph", "GeomSubset", "SkelAnimation", "BlendShape"};
        return !none.contains(p.type);
    }

    /// Objeto con su sitio, colgado de `parent`.
    size_t makeNode(const Prim& prim, size_t parent) {
        Scene::Node n;
        n.parent = int64_t(parent);
        // Sin clase, un objeto solo agrupa: ni esconde ni mueve.
        if (!prim.type.empty()) n.visibility = prim.attr("visibility");
        track(n.visibility);
        if (!hasPlace(prim)) return addNode(std::move(n));
        const auto order = prim.value("xformOpOrder", time_);
        using Step = Scene::Node::Step;
        for (std::string op : order ? order->texts() : std::vector<std::string>()) {
            if (op == "!resetXformStack!") {
                n.steps.clear();
                n.fresh = true;
                continue;
            }
            Step s;
            if (op.starts_with("!invert!")) {
                s.inverse = true;
                op.erase(0, 8);
            }
            s.value = prim.attr(op);
            std::string kind = op.starts_with("xformOp:") ? op.substr(8) : op;
            kind.resize(std::min(kind.find(':'), kind.size()));
            const auto letters = [&](size_t from) {
                s.axes = kind.substr(from);
                return s.axes.find_first_not_of("XYZ") == std::string::npos;
            };
            bool known = true;
            if (kind == "transform") s.kind = Step::Kind::Matrix;
            else if (kind == "orient") s.kind = Step::Kind::Orient;
            else if (kind.starts_with("translate")) known = letters(9) && s.axes.size() <= 1;
            else if (kind.starts_with("scale")) s.kind = Step::Kind::Scale, known = letters(5) && s.axes.size() <= 1;
            else if (kind.starts_with("rotate")) s.kind = Step::Kind::Turn, known = letters(6) && (s.axes.size() == 1 || s.axes.size() == 3);
            else known = false;
            if (!known) {
                stage_.warn("No se entiende el movimiento «" + op + "»");
                continue;
            }
            track(s.value);
            n.steps.push_back(std::move(s));
        }
        return addNode(std::move(n));
    }

    /// Lugar de un objeto cualquiera, aunque aún no se haya llegado a él.
    size_t nodeAt(const PrimPtr& prim) {
        if (const auto it = nodeOf_.find(prim->path); it != nodeOf_.end()) return it->second;
        const size_t up = prim->parent ? nodeAt(prim->parent) : 0;
        const size_t made = makeNode(*prim, up);
        return nodeOf_[prim->path] = made;
    }

    /// Cierto si no se ve nunca, o si solo importa el primer fotograma y en él está escondido.
    bool isHidden(const Attr& visibility) const {
        if (moving_ && visibility.animated())
            return std::all_of(visibility.from->samples->begin(), visibility.from->samples->end(), [&](const Sample& s) {
                const auto v = visibility.layer->load(s.value);
                return v && v->text() == "invisible";
            });
        const auto v = visibility.at(time_);
        return v && v->text() == "invisible";
    }

    void visitChildren(const PrimPtr& prim, size_t node, const std::string& purpose, int depth) {
        if (depth > kMostDepth) throw CookError("El archivo USD tiene demasiados objetos unos dentro de otros");
        for (const std::string& name : prim->childNames())
            if (const PrimPtr child = stage_.child(prim, name)) visit(child, node, purpose, depth + 1, false);
    }

    void visit(const PrimPtr& prim, size_t parent, std::string purpose, int depth, bool wanted) {
        if (++visited_ > kMostObjects) throw CookError("El archivo USD tiene demasiados objetos");
        if (!prim->active || (!wanted && (!prim->defined || prim->abstract))) return;
        const std::string& type = prim->type;
        static const std::set<std::string_view> quiet{"Material", "Shader", "NodeGraph", "GeomSubset", "SkelAnimation", "BlendShape"};
        if (quiet.contains(type)) return;
        if (const std::string own = prim->token("purpose", time_); !type.empty() && !own.empty()) purpose = own;
        size_t node = 0;
        if (const auto it = nodeOf_.find(prim->path); it != nodeOf_.end()) node = it->second;
        else node = nodeOf_[prim->path] = makeNode(*prim, parent);
        if (isHidden(scene_->nodes[node].visibility)) return;
        if (purpose != "guide" && purpose != "proxy") {
            using Kind = Body::Kind;
            if (type == "Mesh") addMesh(prim, node);
            else if (type == "Points") addCloud(prim, node);
            else if (type == "Cube") addSolid(prim, node, Kind::Cube, {"size"}, {2});
            else if (type == "Sphere") addSolid(prim, node, Kind::Sphere, {"radius"}, {1});
            else if (type == "Cylinder") addSolid(prim, node, Kind::Cylinder, {"radius", "height"}, {1, 2});
            else if (type == "Cylinder_1") addSolid(prim, node, Kind::Cylinder, {"radiusBottom", "height"}, {1, 2});
            else if (type == "Cone") addSolid(prim, node, Kind::Cone, {"radius", "height"}, {1, 2});
            else if (type == "Capsule") addSolid(prim, node, Kind::Capsule, {"radius", "height", "radius", "radius"}, {0.5, 1, 0.5, 0.5});
            else if (type == "Capsule_1") addSolid(prim, node, Kind::Capsule, {"radiusBottom", "height", "radiusBottom", "radiusTop"}, {0.5, 1, 0.5, 0.5});
            else if (type == "Plane") addSolid(prim, node, Kind::Plane, {"width", "length"}, {2, 2});
            else if (type == "PointInstancer") return addCrowd(prim, node, purpose, depth);
            else if (!isSilent(type)) stage_.warn("El archivo tiene objetos de clase «" + type + "», que no se pueden leer");
        }
        if (type == "PointInstancer") return;
        visitChildren(prim, node, purpose, depth);
    }

    /// Cosas de una escena que no son superficies.
    static bool isSilent(std::string_view type) {
        static const std::set<std::string_view> known{"", "Xform", "Scope", "Camera", "SkelRoot", "Skeleton", "LightFilter", "GeometryLight"};
        return known.contains(type) || type.ends_with("Light") || type.starts_with("Render") || type.starts_with("Physics") || type.starts_with("Preliminary_");
    }

    // --- Datos de las mallas

    Primvar primvar(const Prim& prim, const std::string& name, size_t corners = 0, size_t points = 0) {
        // Los que valen para todo un objeto sirven también a sus hijos.
        for (const Prim* p = &prim; p; p = p->parent.get()) {
            const Attr a = p->attr("primvars:" + name);
            if (!a) continue;
            if (p != &prim && !a.interpolation.empty() && a.interpolation != "constant") continue;
            Primvar out;
            out.values = a.at(time_);
            const Attr index = p->attr("primvars:" + name + ":indices");
            out.index = index.at(time_);
            animatedLook_ |= a.animated() || index.animated();
            const std::string& per = a.interpolation;
            const size_t count = out.index ? out.index->size() : out.values ? out.values->count() : 0;
            if (per == "faceVarying" || (per.empty() && count > 1 && count == corners)) out.per = Primvar::Per::Corner;
            else if (per == "vertex" || per == "varying" || (per.empty() && count > 1 && count == points)) out.per = Primvar::Per::Point;
            else if (per == "uniform") out.per = Primvar::Per::Face;
            return out;
        }
        return {};
    }

    /// Material de un objeto: el suyo, el del más cercano de los que cuelga, o uno que manda desde arriba.
    std::string boundMaterial(const Prim& prim) {
        std::string out;
        for (const Prim* p = &prim; p; p = p->parent.get()) {
            for (const char* name : {"material:binding", "material:binding:preview", "material:binding:full"}) {
                const auto to = p->targets(name);
                if (to.empty()) continue;
                const bool stronger = std::any_of(p->opinions.begin(), p->opinions.end(), [&](const Prim::Opinion& o) {
                    const auto it = o.spec->properties.find(name);
                    return it != o.spec->properties.end() && it->second.stronger;
                });
                if (out.empty() || stronger) out = to[0];
                break;
            }
            for (const auto& o : p->opinions)
                if (const auto it = o.spec->properties.lower_bound("material:binding:collection:"); it != o.spec->properties.end() && it->first.starts_with("material:binding:collection:"))
                    stage_.warn("El archivo reparte materiales con colecciones, y eso no se puede leer");
        }
        return out;
    }

    /// Número de un material en `Parts`, o -1.
    int32_t materialId(const std::string& path) {
        if (path.empty()) return -1;
        const auto [it, isNew] = materials_.try_emplace(path, -1);
        if (isNew)
            if (const Look* look = looks_->of(path)) {
                animatedLook_ |= look->animated;
                it->second = int32_t(out_.materials.size());
                out_.materials.push_back(look->material);
            }
        return it->second;
    }

    /// Un material con otro color, en luz. Aquí el color es de cada cara.
    int32_t painted(int32_t material, const Vec3& tint, float opacity) {
        if (!tint.allFinite() || !std::isfinite(opacity)) return material;
        const auto [it, isNew] = tinted_.try_emplace({material, tint.x(), tint.y(), tint.z(), opacity}, int32_t(out_.materials.size()));
        if (isNew) {
            Material m;
            if (material >= 0) m = out_.materials[size_t(material)];
            m.color = toDisplay(tint).cwiseMin(1.f);
            if (material < 0) m.glass = std::clamp(1 - opacity, 0.f, 1.f);
            out_.materials.push_back(m);
        }
        return it->second;
    }

    /// Materiales de las caras de un cuerpo, y coordenadas de sus esquinas. `kept` son los números que tenían en el archivo.
    void dress(const PrimPtr& prim, Body& b, const std::vector<int32_t>& kept, const std::vector<int32_t>& cornerOf, size_t faces, size_t corners) {
        const std::string whole = boundMaterial(*prim);
        std::vector<std::string> paths{whole};
        std::vector<int32_t> which(faces, 0);
        for (const std::string& name : prim->childNames()) {
            const PrimPtr child = stage_.child(prim, name);
            if (!child || child->type != "GeomSubset" || !child->active) continue;
            const std::string family = child->token("familyName", time_), kind = child->token("elementType", time_);
            const auto to = boundMaterial(*child);
            if (to.empty() || (!family.empty() && family != "materialBind")) continue;
            if (!kind.empty() && kind != "face") {
                stage_.warn("Una parte de «" + prim->name() + "» no se reparte por caras y se ignora");
                continue;
            }
            const Attr list = child->attr("indices");
            animatedLook_ |= list.animated();
            if (const auto v = list.at(time_))
                for (size_t i = 0; i < v->size(); ++i)
                    if (const double f = v->number(i); f >= 0 && f < double(faces)) which[size_t(f)] = int32_t(paths.size());
            paths.push_back(to);
        }
        struct Group {
            int32_t id = -1;
            const Look* look = nullptr;
            Primvar uv, color, opacity;
        };
        std::vector<Group> groups;
        for (size_t g = 0; g < paths.size(); ++g) {
            Group group;
            group.id = materialId(paths[g]);
            if (group.id >= 0) group.look = looks_->of(paths[g]);
            const std::string uv = group.look && !group.look->uv.empty() ? group.look->uv : usualUv(*prim);
            if (b.kind == Body::Kind::Points && !uv.empty()) group.uv = primvar(*prim, uv, corners, b.rest.size());
            if (group.uv && group.uv.values->width != 2) group.uv = {};
            if (group.look && group.look->mapped && !group.uv && std::find(which.begin(), which.end(), int32_t(g)) != which.end())
                stage_.warn("«" + prim->name() + "» usa imágenes, pero no trae coordenadas para colocarlas");
            const std::string color = group.id < 0 ? "displayColor" : group.look->color;
            if (!color.empty()) group.color = primvar(*prim, color, corners, b.rest.size());
            if (group.color && group.color.values->width != 3) group.color = {};
            if (group.id < 0) group.opacity = primvar(*prim, "displayOpacity", corners, b.rest.size());
            groups.push_back(std::move(group));
        }
        const bool mapped = std::any_of(groups.begin(), groups.end(), [](const Group& g) { return bool(g.uv); });
        for (size_t f = 0; f < kept.size(); ++f) {
            const auto face = size_t(kept[f]);
            const Group& g = groups[size_t(which[face])];
            const auto first = size_t(b.starts[f]), last = size_t(b.starts[f + 1]);
            const auto mean = [&](const Primvar& from, size_t width) {
                Vec3 sum = Vec3::Zero();
                float count = 0;
                for (size_t k = first; k < last; ++k) {
                    const int64_t row = from.row(size_t(cornerOf[k]), size_t(b.vertices[k]), face);
                    if (row < 0) continue;
                    for (size_t c = 0; c < width; ++c) sum[Eigen::Index(c)] += float(from.values->number(size_t(row) * width + c));
                    ++count;
                }
                return count > 0 ? Vec3(sum / count) : Vec3(Vec3::Constant(kNoUv.x()));
            };
            int32_t id = g.id;
            if (g.color || g.opacity) {
                const Vec3 tint = g.color ? mean(g.color, 3) : Vec3(toLinear(Material().color));
                id = painted(id, tint, g.opacity ? mean(g.opacity, 1).x() : 1.f);
            }
            b.material.push_back(id);
            if (!mapped) continue;
            for (size_t k = first; k < last; ++k) {
                Vec2 uv = kNoUv;
                if (const int64_t row = g.uv ? g.uv.row(size_t(cornerOf[k]), size_t(b.vertices[k]), face) : -1; row >= 0) {
                    uv = Vec2(float(g.uv.values->number(2 * size_t(row))), float(g.uv.values->number(2 * size_t(row) + 1)));
                    if (g.look) {
                        uv = Vec2(g.look->place * uv);
                        if (!g.look->wraps && (uv.array() < -0.001f || uv.array() > 1.001f).any()) stage_.warn("Una imagen que no se repite se sale de sus bordes; aquí se repetirá");
                    }
                }
                b.uvs.push_back(uv);
            }
        }
    }

    /// Las coordenadas que llevaría un material sin nombrarlas.
    static std::string usualUv(const Prim& prim) {
        for (const char* name : {"st", "UVMap", "uv", "map1", "st0", "st1"})
            if (prim.attr(std::string("primvars:") + name)) return name;
        for (const std::string& name : prim.propertyNames())
            if (name.starts_with("primvars:") && prim.attr(name).type.starts_with("texCoord2")) return name.substr(9);
        return {};
    }

    void add(Body body, size_t node, size_t shown) {
        body.starts.shrink_to_fit();
        if ((held_ += body.vertices.size() + body.rest.size()) > kMostPoints) throw CookError("El archivo tiene demasiados puntos");
        scene_->shapes.push_back({scene_->bodies.size(), node, shown, 0});
        scene_->bodies.push_back(std::move(body));
    }

    static bool finite(const std::vector<Vec3>& points) {
        return std::all_of(points.begin(), points.end(), [](const Vec3& p) { return p.allFinite(); });
    }

    bool readPoints(const PrimPtr& prim, Body& b) {
        b.points = prim->attr("points");
        const auto v = b.points.at(time_);
        if (!v || v->count() == 0) return false;
        if (v->width != 3 || v->count() > kMostPoints) return false;
        b.rest.resize(v->count());
        for (size_t i = 0; i < b.rest.size(); ++i) b.rest[i] = Vec3(float(v->number(3 * i)), float(v->number(3 * i + 1)), float(v->number(3 * i + 2)));
        if (!finite(b.rest)) throw CookError("El archivo tiene coordenadas imposibles");
        b.moves = track(b.points);
        return true;
    }

    /// Cierto si una lista es la misma en todos los fotogramas.
    static bool steady(const Attr& a) {
        if (!a.animated()) return true;
        const auto& list = *a.from->samples;
        const ValuePtr first = a.layer->load(list[0].value);
        for (size_t i = 1; i < list.size(); ++i) {
            if (list[i].value.place && list[i].value.place == list[0].value.place) continue;
            const ValuePtr other = a.layer->load(list[i].value);
            if (first->data != other->data) return false;
        }
        return true;
    }

    void addMesh(const PrimPtr& prim, size_t node) {
        Body b;
        const Attr counts = prim->attr("faceVertexCounts"), indices = prim->attr("faceVertexIndices");
        const auto sizes = counts.at(time_), corners = indices.at(time_);
        const bool some = readPoints(prim, b);
        if (!some && !b.points.animated()) return;
        if (!some || !sizes || !corners || sizes->size() == 0) {
            if (b.points.animated()) stage_.warn("«" + prim->name() + "» está vacía en el primer fotograma y se ignora");
            return;
        }
        if (moving_ && !(steady(counts) && steady(indices))) {
            stage_.warn("Las caras de «" + prim->name() + "» cambian con el tiempo; se queda como en el primer fotograma");
            b.moves = false;
        }
        const std::string subdivision = prim->token("subdivisionScheme", time_);
        if (!subdivision.empty() && subdivision != "none") stage_.warn("El archivo pide suavizar sus mallas al dibujarlas; se leen sin suavizar");
        std::set<int64_t> holes;
        if (const auto v = prim->value("holeIndices", time_))
            for (size_t i = 0; i < v->size(); ++i) holes.insert(int64_t(v->number(i)));
        const bool left = prim->token("orientation", time_) == "leftHanded";
        std::vector<int32_t> kept, cornerOf;
        size_t at = 0;
        const auto broken = [&] { stage_.warn("La malla «" + prim->name() + "» está dañada y se ignora"); };
        for (size_t f = 0; f < sizes->size(); ++f) {
            const double n = sizes->number(f);
            if (!(n >= 0) || n > double(corners->size() - at)) return broken();
            const auto count = size_t(n);
            if (count >= 3 && !holes.contains(int64_t(f))) {
                for (size_t k = 0; k < count; ++k) {
                    const size_t c = at + (left ? count - 1 - k : k);
                    const double v = corners->number(c);
                    if (!(v >= 0 && v < double(b.rest.size()))) return broken();
                    b.vertices.push_back(int32_t(v));
                    cornerOf.push_back(int32_t(c));
                }
                b.starts.push_back(int32_t(b.vertices.size()));
                kept.push_back(int32_t(f));
            }
            at += count;
        }
        if (at != corners->size()) return broken();
        dress(prim, b, kept, cornerOf, sizes->size(), corners->size());
        const size_t follows = bindSkeleton(prim, b, node);
        add(std::move(b), follows, node);
    }

    void addSolid(const PrimPtr& prim, size_t node, Body::Kind kind, std::vector<const char*> names, std::vector<double> usual) {
        Body b;
        b.kind = kind;
        for (size_t k = 0; k < names.size(); ++k) {
            b.usual[k] = usual[k];
            b.sizes[k] = prim->attr(names[k]);
            if (track(b.sizes[k])) b.moves = true;
        }
        const std::string axis = prim->token("axis", time_);
        b.axis = axis == "X" ? 0 : axis == "Y" ? 1 : 2;
        b.rest = solid(kind, sizesAt(b, time_), b.axis, &b.starts, &b.vertices);
        if (!finite(b.rest)) throw CookError("El archivo tiene coordenadas imposibles");
        std::vector<int32_t> kept, cornerOf;
        for (size_t f = 0; f + 1 < b.starts.size(); ++f) kept.push_back(int32_t(f));
        for (size_t c = 0; c < b.vertices.size(); ++c) cornerOf.push_back(int32_t(c));
        dress(prim, b, kept, cornerOf, kept.size(), cornerOf.size());
        add(std::move(b), node, node);
    }

    void addCloud(const PrimPtr& prim, size_t node) {
        Body b;
        if (!readPoints(prim, b)) return;
        if (b.moves && moving_) {
            // Las partículas nacen y mueren: solo se pueden seguir si son siempre las mismas.
            const auto& list = *b.points.from->samples;
            if (std::any_of(list.begin(), list.end(), [&](const Sample& s) {
                    const auto v = b.points.layer->load(s.value);
                    return v->count() != b.rest.size();
                })) {
                stage_.warn("El número de puntos de «" + prim->name() + "» cambia con el tiempo; se queda como en el primer fotograma");
                b.moves = false;
            }
        }
        if (const Primvar color = primvar(*prim, "displayColor", 0, b.rest.size()); color && color.values->width == 3)
            for (size_t i = 0; i < b.rest.size(); ++i) {
                const int64_t row = color.row(i, i, 0);
                Vec3 c = toLinear(Material().color);
                if (row >= 0) c = Vec3(float(color.values->number(3 * size_t(row))), float(color.values->number(3 * size_t(row) + 1)), float(color.values->number(3 * size_t(row) + 2)));
                b.colors.push_back(c.allFinite() ? Vec3(toDisplay(c).cwiseMin(1.f)) : Vec3(Material().color));
            }
        loose_ = true;
        add(std::move(b), node, node);
    }

    // --- Copias

    void addCrowd(const PrimPtr& prim, size_t node, const std::string& purpose, int depth) {
        const auto prototypes = prim->targets("prototypes");
        const Attr which = prim->attr("protoIndices");
        const auto list = which.at(time_);
        Scene::Crowd crowd;
        crowd.positions = prim->attr("positions");
        crowd.turns = prim->attr("orientationsf");
        if (!crowd.turns) crowd.turns = prim->attr("orientations");
        crowd.scales = prim->attr("scales");
        crowd.hidden = prim->attr("invisibleIds");
        crowd.ids = prim->attr("ids");
        const auto positions = crowd.positions.at(time_);
        if (!list || !positions || list->size() == 0) return;
        if (positions->width != 3 || positions->count() < list->size()) return stage_.warn("El reparto de copias «" + prim->name() + "» está dañado y se ignora");
        for (const Attr* a : {&crowd.positions, &crowd.turns, &crowd.scales, &crowd.hidden}) track(*a);
        if (moving_ && !steady(which)) stage_.warn("Las copias de «" + prim->name() + "» cambian con el tiempo; se siguen las del primer fotograma");
        const int64_t number = int64_t(scene_->crowds.size());
        scene_->crowds.push_back(std::move(crowd));

        // Cada modelo se lee una vez y luego se repite.
        struct Model {
            size_t firstNode = 0, lastNode = 0;
            std::vector<Scene::Shape> shapes;
        };
        std::vector<Model> models;
        for (const std::string& path : prototypes) {
            Model m;
            const PrimPtr source = stage_.find(path);
            auto known = std::exchange(nodeOf_, {});
            auto shapes = std::exchange(scene_->shapes, {});
            m.firstNode = scene_->nodes.size();
            const size_t stand = addNode({});
            if (source) {
                if (source->parent) nodeOf_[source->parent->path] = stand;
                visit(source, stand, purpose, depth + 1, true);
            } else stage_.warn("No se encuentra el modelo «" + path + "»");
            m.lastNode = scene_->nodes.size();
            m.shapes = std::exchange(scene_->shapes, std::move(shapes));
            nodeOf_ = std::move(known);
            models.push_back(std::move(m));
        }
        for (size_t i = 0; i < list->size(); ++i) {
            const double k = list->number(i);
            if (!(k >= 0 && k < double(models.size()))) {
                stage_.warn("El reparto de copias «" + prim->name() + "» usa un modelo que no existe");
                continue;
            }
            const Model& m = models[size_t(k)];
            if (m.shapes.empty()) continue;
            // El primer nodo del modelo pasa a ser la copia.
            const size_t base = scene_->nodes.size();
            const auto copied = [&](size_t n) { return n < m.firstNode ? n : n - m.firstNode + base; };
            for (size_t n = m.firstNode; n < m.lastNode; ++n) {
                Scene::Node copy = scene_->nodes[n];
                if (copy.parent >= 0) copy.parent = int64_t(copied(size_t(copy.parent)));
                if (n == m.firstNode) {
                    copy.parent = int64_t(node);
                    copy.crowd = number;
                    copy.item = i;
                }
                addNode(std::move(copy));
            }
            for (Scene::Shape s : m.shapes) {
                s.node = copied(s.node);
                s.shown = copied(s.shown);
                if ((held_ += scene_->bodies[s.body].rest.size()) > kMostPoints) throw CookError("El archivo tiene demasiados puntos");
                scene_->shapes.push_back(s);
            }
        }
    }

    // --- Esqueletos

    /// Lo que dice un objeto o el más cercano de los que cuelga, sin pasar de su SkelRoot.
    template <class F>
    static const Prim* upwards(const Prim* p, F&& found) {
        for (; p; p = p->parent.get()) {
            if (found(*p)) return p;
            if (p->type == "SkelRoot") break;
        }
        return nullptr;
    }

    int64_t skeleton(const std::string& path) {
        const auto [it, isNew] = skeletons_.try_emplace(path, -1);
        if (!isNew) return it->second;
        const PrimPtr prim = stage_.find(path);
        if (!prim || prim->type != "Skeleton") {
            stage_.warn("No se encuentra el esqueleto «" + path + "»");
            return -1;
        }
        Scene::Skeleton s;
        const auto names = prim->value("joints", time_), bind = prim->value("bindTransforms", time_), rest = prim->value("restTransforms", time_);
        const size_t count = names ? names->texts().size() : 0;
        const bool posed = rest && rest->width == 16 && rest->count() == count;
        std::map<std::string, size_t> number;
        for (size_t i = 0; i < count; ++i) {
            const std::string& name = names->texts()[i];
            int64_t up = -1;
            for (std::string p = name; up < 0;) {
                const size_t cut = p.rfind('/');
                if (cut == std::string::npos || cut == 0) break;
                p.resize(cut);
                if (const auto n = number.find(p); n != number.end()) up = int64_t(n->second);
            }
            number[name] = i;
            s.parents.push_back(up);
            const Eigen::Matrix4d inverse = bind ? Eigen::Matrix4d(matrixOf(*bind, i).inverse()) : Eigen::Matrix4d(Eigen::Matrix4d::Identity());
            s.inverseBind.push_back(inverse.allFinite() ? inverse : Eigen::Matrix4d(Eigen::Matrix4d::Identity()));
            s.rest.push_back(posed ? matrixOf(*rest, i) : Eigen::Matrix4d(Eigen::Matrix4d::Identity()));
        }
        s.animated.assign(count, -1);
        std::string source;
        upwards(prim.get(), [&](const Prim& p) {
            const auto to = p.targets("skel:animationSource");
            if (!to.empty()) source = to[0];
            return !to.empty();
        });
        if (!source.empty()) {
            if (const PrimPtr a = stage_.find(source); a && a->type == "SkelAnimation") {
                if (const auto joints = a->value("joints", time_))
                    for (size_t i = 0; i < joints->texts().size(); ++i)
                        if (const auto n = number.find(joints->texts()[i]); n != number.end()) s.animated[n->second] = int64_t(i);
                s.moves = a->attr("translations");
                s.turns = a->attr("rotations");
                s.scales = a->attr("scales");
                s.shapeWeights = a->attr("blendShapeWeights");
                for (const Attr* one : {&s.moves, &s.turns, &s.scales, &s.shapeWeights}) track(*one);
                if (const auto shapes = a->value("blendShapes", time_)) s.shapeNames = shapes->texts();
            } else stage_.warn("No se encuentra la animación «" + source + "»");
        }
        s.node = nodeAt(prim);
        scene_->skeletons.push_back(std::move(s));
        return skeletons_[path] = int64_t(scene_->skeletons.size()) - 1;
    }

    /// Une una malla a su esqueleto. Devuelve el objeto con el que se mueve.
    size_t bindSkeleton(const PrimPtr& prim, Body& b, size_t node) {
        const Prim* top = prim.get();
        while (top && top->type != "SkelRoot") top = top->parent.get();
        if (!top) return node;
        std::string path;
        upwards(prim.get(), [&](const Prim& p) {
            const auto to = p.targets("skel:skeleton");
            if (!to.empty()) path = to[0];
            return !to.empty();
        });
        if (path.empty()) return node;
        b.skeleton = skeleton(path);
        if (b.skeleton < 0) return node;
        readShapes(prim, b);
        const Scene::Skeleton& s = scene_->skeletons[size_t(b.skeleton)];
        const auto inherited = [&](const char* name) {
            Attr out;
            upwards(prim.get(), [&](const Prim& p) { return bool(out = p.attr(name)); });
            return out;
        };
        const Attr joints = inherited("primvars:skel:jointIndices"), weights = inherited("primvars:skel:jointWeights");
        const auto index = joints.at(time_), amount = weights.at(time_);
        if (!index || !amount || index->size() == 0) return node;
        const auto broken = [&] {
            stage_.warn("Los pesos de «" + prim->name() + "» están dañados; no sigue a su esqueleto");
            return node;
        };
        b.influences = size_t(std::max(joints.elementSize, 1));
        b.rigid = joints.interpolation != "vertex";
        if (index->size() != amount->size() || index->size() != b.influences * (b.rigid ? 1 : b.rest.size())) return broken();
        // La malla puede nombrar solo algunos huesos, y en otro orden.
        std::vector<int32_t> to;
        if (const auto own = inherited("skel:joints").at(time_)) {
            const auto names = stage_.find(path)->value("joints", time_);
            std::map<std::string, int32_t> number;
            for (size_t i = 0; names && i < names->texts().size(); ++i) number[names->texts()[i]] = int32_t(i);
            for (const std::string& name : own->texts()) {
                const auto it = number.find(name);
                if (it == number.end()) return broken();
                to.push_back(it->second);
            }
        }
        for (size_t i = 0; i < index->size(); ++i) {
            const double j = index->number(i), w = amount->number(i);
            const bool used = w != 0 && std::isfinite(w);
            const size_t limit = to.empty() ? s.parents.size() : to.size();
            if (used && !(j >= 0 && j < double(limit))) return broken();
            b.joints.push_back(!used ? 0 : to.empty() ? int32_t(j) : to[size_t(j)]);
            b.weights.push_back(used ? float(w) : 0.f);
        }
        if (const auto m = inherited("primvars:skel:geomBindTransform").at(time_)) b.bind = matrixOf(*m);
        if (const std::string how = prim->token("primvars:skel:skinningMethod", time_); !how.empty() && how != "classicLinear")
            stage_.warn("El esqueleto pide un tipo de piel que no se puede leer; se usa la normal");
        b.skinned = true;
        return s.node;
    }

    void readShapes(const PrimPtr& prim, Body& b) {
        const auto names = prim->value("skel:blendShapes", time_);
        const auto from = prim->targets("skel:blendShapeTargets");
        const auto& channels = scene_->skeletons[size_t(b.skeleton)].shapeNames;
        if (!names || channels.empty()) return;
        for (size_t i = 0; i < std::min(names->texts().size(), from.size()); ++i) {
            const auto channel = std::find(channels.begin(), channels.end(), names->texts()[i]);
            const PrimPtr shape = stage_.find(from[i]);
            if (channel == channels.end() || !shape) continue;
            Scene::Blend blend;
            blend.channel = size_t(channel - channels.begin());
            bool good = true;
            if (const auto points = shape->value("pointIndices", time_))
                for (size_t k = 0; k < points->size(); ++k) {
                    const double p = points->number(k);
                    good = good && p >= 0 && p < double(b.rest.size());
                    blend.points.push_back(good ? int32_t(p) : 0);
                }
            const size_t wanted = blend.points.empty() ? b.rest.size() : blend.points.size();
            const auto add = [&](const std::string& name, double weight) {
                const auto v = shape->value(name, time_);
                if (!v || v->width != 3 || v->count() != wanted || !std::isfinite(weight)) return false;
                Scene::Target t;
                t.weight = weight;
                for (size_t k = 0; k < wanted; ++k) t.offsets.push_back(Vec3(float(v->number(3 * k)), float(v->number(3 * k + 1)), float(v->number(3 * k + 2))));
                blend.targets.push_back(std::move(t));
                return true;
            };
            good = good && add("offsets", 1);
            for (const std::string& name : shape->propertyNames()) {
                if (!name.starts_with("inbetweens:") || name.find(':', 11) != std::string::npos) continue;
                const Attr a = shape->attr(name);
                if (a && std::isfinite(a.from->weight)) good = good && add(name, a.from->weight);
            }
            if (good) b.blends.push_back(std::move(blend));
            else stage_.warn("La forma «" + names->texts()[i] + "» de «" + prim->name() + "» está dañada y se ignora");
        }
    }

    // --- Resultado

    void writeFaces() {
        const auto placed = scene_->place(time_);
        std::vector<std::vector<Eigen::Matrix4d>> bones;
        for (const auto& s : scene_->skeletons) bones.push_back(scene_->bones(s, time_));
        size_t total = 0;
        bool mapped = false;
        for (const Scene::Shape& s : scene_->shapes) {
            total += scene_->bodies[s.body].vertices.size();
            mapped = mapped || !scene_->bodies[s.body].uvs.empty();
        }
        if (total > kMostPoints) throw CookError("El archivo tiene demasiadas caras");
        for (const Scene::Shape& s : scene_->shapes) {
            const Body& b = scene_->bodies[s.body];
            // Una escala negativa da la vuelta a las caras.
            Eigen::Matrix4d m = placed.matrix[s.node];
            if (b.skinned) m = m * bones[size_t(b.skeleton)][size_t(b.joints[0])] * b.bind;
            const bool mirrored = m.topLeftCorner<3, 3>().determinant() < 0;
            for (size_t f = 0; f + 1 < b.starts.size(); ++f) {
                const auto first = size_t(b.starts[f]), last = size_t(b.starts[f + 1]);
                for (size_t k = first; k < last; ++k) {
                    const size_t c = mirrored ? last - 1 - (k - first) : k;
                    out_.vertices.push_back(int32_t(s.base) + b.vertices[c]);
                    if (mapped) out_.uvs.push_back(b.uvs.empty() ? kNoUv : b.uvs[c]);
                }
                out_.closeFace(b.material[f]);
            }
        }
    }

    void writeColors() {
        for (const Scene::Shape& s : scene_->shapes) {
            const Body& b = scene_->bodies[s.body];
            for (size_t i = 0; i < b.rest.size(); ++i) out_.pointColors.push_back(b.colors.empty() ? Vec3(Material().color) : b.colors[i]);
        }
    }

    const ImportOptions& options_;
    Stage stage_;
    const bool moving_;
    double time_ = 0, first_ = kAlways * 10, last_ = -kAlways * 10;
    std::unique_ptr<Looks> looks_;
    std::unique_ptr<Scene> scene_ = std::make_unique<Scene>();
    std::map<std::string, size_t> nodeOf_;
    std::map<std::string, int64_t> skeletons_;
    std::map<std::string, int32_t> materials_;
    std::map<std::tuple<int32_t, float, float, float, float>, int32_t> tinted_;
    size_t visited_ = 0, held_ = 0;
    bool animatedLook_ = false, loose_ = false;
    Parts out_;
};

std::unique_ptr<Scene> load(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts, bool moving) {
    Files files(options, path, bytes);
    return SceneReader(files, options, moving).read(parts);
}

}  // namespace

Parts readUsd(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options) {
    Parts parts;
    load(bytes, path, options, parts, false);
    return parts;
}

std::unique_ptr<Rig> usdRig(std::string_view bytes, const std::filesystem::path& path, const ImportOptions& options, Parts& parts) {
    return load(bytes, path, options, parts, true);
}

}  // namespace ff::formats
