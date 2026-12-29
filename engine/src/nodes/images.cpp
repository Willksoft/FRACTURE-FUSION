#include "ff/picture.h"

#include "compositing.h"
#include "ff/files.h"
#include "ff/sequence.h"
#include "hash.h"
#include "nodes/nodes.h"
#include "ffmpeg.h"
#include "video.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace ff::nodes {
namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

const Picture& picture(const CookContext& c, size_t input) {
    if (const auto& p = c.input(input).picture) return *p;
    throw CookError("Aquí hace falta una imagen. Para convertir una escena en imagen, usa «Renderizar escena»");
}

Geometry deliver(CookContext& c, Picture p) {
    c.checkCancelled();
    Geometry g;
    g.picture = std::make_shared<const Picture>(std::move(p));
    return g;
}

template <class F>
void eachPixel(const Picture& p, F&& f) {
    tbb::parallel_for(0, p.height, [&](int y) {
        for (int x = 0; x < p.width; ++x) f(x, y, p.index(x, y));
    });
}

float light(const Vec4& c) { return c.x() * 0.2126f + c.y() * 0.7152f + c.z() * 0.0722f; }
Vec4 join(const Vec3& c, float alpha) { return {c.x(), c.y(), c.z(), alpha}; }
Vec4 opaque(const Vec3& c) { return join(c, 1); }
float smooth(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

/// Cuánto deja pasar la máscara conectada en `input` en cada punto de una imagen de ese tamaño.
class Mask {
public:
    Mask(const CookContext& c, size_t input, const Picture& target) {
        if (!c.hasInput(input)) return;
        mask_ = &picture(c, input);
        dx_ = (target.width - mask_->width) / 2;
        dy_ = (target.height - mask_->height) / 2;
    }
    float at(int x, int y) const {
        if (!mask_) return 1;
        x -= dx_, y -= dy_;
        return x < 0 || y < 0 || x >= mask_->width || y >= mask_->height ? 0.f : std::clamp(light(mask_->at(x, y)), 0.f, 1.f);
    }

private:
    const Picture* mask_ = nullptr;
    int dx_ = 0, dy_ = 0;
};

/// Cambia los colores de la entrada 0 donde lo permite la máscara de la entrada 1.
template <class F>
Geometry recolor(CookContext& c, F&& f) {
    const Picture& in = picture(c, 0);
    Picture out = in;
    const Mask mask(c, 1, in);
    eachPixel(in, [&](int x, int y, size_t i) {
        const float m = mask.at(x, y);
        if (m > 0) out.color[i] = in.color[i] + (f(in.color[i], i) - in.color[i]) * m;
    });
    return deliver(c, std::move(out));
}

float pixels(const CookContext& c, std::string_view name, const Picture& p) { return float(c.getFloat(name)) / 100 * float(p.height); }

ParamSpec widthParam() { return ParamSpec::integer("width", "Ancho", 1280, 64, 3840).limits(1, Picture::kMaxSide); }
ParamSpec heightParam() { return ParamSpec::integer("height", "Alto", 720, 64, 2160).limits(1, Picture::kMaxSide); }
ParamSpec sizeParam(double value, double softMax = 10) {
    return ParamSpec::real("size", "Tamaño (% del alto)", value, 0, softMax).limits(0, 50).tip("En partes de la imagen: se ve igual a cualquier resolución.");
}
ParamSpec colorParam(std::string name, std::string label, Vec3 value) { return ParamSpec::vector(std::move(name), std::move(label), value, 0, 1).limits(0, 1); }
const InputSpec kImage{"Imagen"}, kMask{"Máscara", true};

Vec4 over(const Vec4& a, const Vec4& b) { return a + b * (1 - std::clamp(a.w(), 0.f, 1.f)); }

Geometry merge(CookContext& c) {
    const Picture &a = picture(c, 0), &b = picture(c, 1);
    const std::string& mode = c.getString("mode");
    const auto mix = float(c.getFloat("mix"));
    const bool byDepth = mode == "depth";
    if (byDepth && (a.depth.empty() || b.depth.empty()))
        throw CookError("Para componer por distancia, las dos imágenes deben venir de «Renderizar escena»");
    const Mask mask(c, 2, b);
    const int dx = (b.width - a.width) / 2, dy = (b.height - a.height) / 2;
    Picture out = b;
    if (!a.depth.empty() && out.depth.empty()) out.depth.assign(out.color.size(), kInf);
    const int kind = mode == "over" ? 0 : mode == "add" ? 1 : mode == "multiply" ? 2 : mode == "screen" ? 3 : mode == "difference" ? 4
                     : mode == "inside" ? 5 : mode == "outside" ? 6 : 7;
    eachPixel(b, [&](int x, int y, size_t i) {
        const int u = x - dx, v = y - dy;
        const bool inside = u >= 0 && v >= 0 && u < a.width && v < a.height;
        const size_t j = inside ? a.index(u, v) : 0;
        const Vec4 front = inside ? a.color[j] : Vec4(Vec4::Zero());
        const Vec4& back = b.color[i];
        const float amount = mix * mask.at(x, y);
        const bool nearer = !byDepth || (inside && a.depth[j] <= b.depth[i]);
        Vec4 r;
        switch (kind) {
            case 0: r = over(front, back); break;
            case 1: r = front + back; break;
            case 2: r = front.cwiseProduct(back) + front * (1 - back.w()) + back * (1 - front.w()); break;
            case 3: r = front + back - front.cwiseProduct(back); break;
            case 4: r = front + back - 2 * (front * back.w()).cwiseMin(back * front.w()); break;
            case 5: r = front * back.w(); break;
            case 6: r = front * (1 - back.w()); break;
            default: r = nearer ? over(front, back) : over(back, front);
        }
        if (kind == 1 || kind == 4) r.w() = front.w() + back.w() - front.w() * back.w();
        out.color[i] = back + (r - back) * amount;
        if (!inside || a.depth.empty() || amount < 0.5f || (kind != 0 && kind != 7)) return;
        if (byDepth ? nearer : front.w() > 0.5f) {
            out.depth[i] = a.depth[j];
            if (!a.normal.empty() && !out.normal.empty()) out.normal[i] = a.normal[j];
        }
    });
    return deliver(c, std::move(out));
}

Geometry grade(CookContext& c) {
    const Vec3 gain = c.getVec3("tint") * float(std::exp2(c.getFloat("exposure")));
    const auto black = float(c.getFloat("black")), gamma = 1 / float(c.getFloat("gamma")), contrast = float(c.getFloat("contrast")),
               saturation = float(c.getFloat("saturation"));
    // Girar el tono es girar alrededor de la línea de los grises.
    const Eigen::Matrix3f turn = Eigen::AngleAxisf(float(c.getFloat("hue") * kPi / 180), Vec3::Ones().normalized()).toRotationMatrix();
    const bool curved = gamma != 1 || contrast != 1;
    return recolor(c, [&](const Vec4& in, size_t) -> Vec4 {
        if (!(in.w() > 0)) return in.cwiseProduct(Vec4(gain.x(), gain.y(), gain.z(), 1));
        Vec3 v = (in.head<3>() / in.w()).cwiseProduct(gain);
        v = v * (1 - black) + Vec3::Constant(black);
        v = turn * v;
        v = Vec3::Constant(v.dot(Vec3(0.2126f, 0.7152f, 0.0722f))) * (1 - saturation) + v * saturation;
        v = v.cwiseMax(0.f);
        if (curved) {
            Vec3 shown = toDisplay(v).array().pow(gamma);
            shown = (shown.array() - 0.5f) * contrast + 0.5f;
            v = toLinear(shown);
        }
        return join(v * in.w(), in.w());
    });
}

Geometry key(CookContext& c) {
    const Vec3 color = c.getVec3("color");
    int k = 0;
    color.maxCoeff(&k);
    // Lo que destaca el color del fondo sobre los otros dos: 1 en el fondo, 0 en los grises.
    const auto excess = [k](const Vec3& v) { return v[k] - std::max(v[(k + 1) % 3], v[(k + 2) % 3]); };
    const float full = excess(color);
    if (full < 0.05f) throw CookError("El fondo tiene que ser claramente verde, azul o rojo");
    const auto tolerance = float(c.getFloat("tolerance")), softness = std::max(float(c.getFloat("softness")), 1e-3f), spill = float(c.getFloat("spill"));
    return recolor(c, [&](const Vec4& in, size_t) -> Vec4 {
        if (!(in.w() > 0)) return in;
        Vec3 v = in.head<3>() / in.w();
        const float alpha = smooth((1 - tolerance - excess(toDisplay(v)) / full) / softness);
        v[k] -= std::max(excess(v), 0.f) * spill;
        return opaque(v) * (in.w() * alpha);
    });
}

Geometry transform(CookContext& c) {
    const Picture& in = picture(c, 0);
    const Vec3 move = c.getVec3("move");
    const auto scale = float(c.getFloat("scale")), turn = float(c.getFloat("turn") * kPi / 180);
    if (move.head<2>().isZero(0) && scale == 1 && turn == 0) return deliver(c, in);
    const Vec2 center = Vec2(float(in.width), float(in.height)) / 2;
    // En la imagen la Y va hacia abajo, y hace falta la operación contraria.
    Eigen::Matrix2f back;
    back << std::cos(turn), -std::sin(turn), std::sin(turn), std::cos(turn);
    back /= scale;
    const Vec2 to = center + Vec2(move.x() * float(in.width), -move.y() * float(in.height));
    return deliver(c, resampled(in, in.width, in.height, back, center - back * to, c.stopToken()));
}

Geometry resize(CookContext& c) {
    const Picture& in = picture(c, 0);
    const int w = c.getInt("width"), h = c.getInt("height");
    if (w == in.width && h == in.height) return deliver(c, in);
    Vec2 step(float(in.width) / float(w), float(in.height) / float(h));
    const std::string& fit = c.getString("fit");
    if (fit == "whole") step.setConstant(step.maxCoeff());
    else if (fit == "fill") step.setConstant(step.minCoeff());
    const Vec2 offset = (Vec2(float(in.width), float(in.height)) - step.cwiseProduct(Vec2(float(w), float(h)))) / 2;
    return deliver(c, resampled(in, w, h, step.asDiagonal(), offset, c.stopToken()));
}

/// Tamaño de lo que dibuja un nodo: el de la imagen conectada o el escrito.
Picture canvas(const CookContext& c) {
    if (!c.hasInput(0)) return {c.getInt("width"), c.getInt("height")};
    const Picture& in = picture(c, 0);
    return {in.width, in.height};
}

Geometry shape(CookContext& c) {
    Picture out = canvas(c);
    const auto h = float(out.height);
    const Vec3 center = c.getVec3("center"), size = c.getVec3("size");
    const Vec2 middle((0.5f + center.x()) * float(out.width), (0.5f - center.y()) * h);
    const Vec2 half = (size.head<2>() * h / 2).cwiseMax(1e-3f);
    const auto turn = float(c.getFloat("turn") * kPi / 180);
    const std::string& kind = c.getString("shape");
    const bool ellipse = kind == "ellipse", rectangle = kind == "rectangle", invert = c.getBool("invert");
    const float edge = std::max(half.minCoeff() * 2 * float(c.getFloat("softness")), 1.f), s = std::sin(turn), k = std::cos(turn);
    eachPixel(out, [&](int x, int y, size_t i) {
        const Vec2 d(float(x) + 0.5f - middle.x(), middle.y() - float(y) - 0.5f), p(k * d.x() + s * d.y(), k * d.y() - s * d.x());
        float v = 0;
        if (ellipse) v = (1 - p.cwiseQuotient(half).norm()) * half.minCoeff() / edge + 0.5f;
        else if (rectangle) v = (half - p.cwiseAbs()).minCoeff() / edge + 0.5f;
        else v = p.y() / (2 * half.y()) + 0.5f;
        v = std::clamp(v, 0.f, 1.f);
        out.color[i].setConstant(invert ? 1 - v : v);
    });
    return deliver(c, std::move(out));
}

Geometry layer(CookContext& c) {
    const Picture& in = picture(c, 0);
    Picture out(in.width, in.height);
    const std::string& name = c.getString("layer");
    const auto start = float(c.getFloat("start")), end = float(c.getFloat("end"));
    if ((name == "depth" && in.depth.empty()) || (name == "normal" && in.normal.empty()))
        throw CookError("Esta imagen no trae esa capa: solo la tienen las de «Renderizar escena»");
    const float range = std::max(end - start, 1e-4f);
    const bool invert = c.getBool("invert");
    eachPixel(in, [&](int, int, size_t i) {
        Vec3 v;
        if (name == "alpha") v.setConstant(std::clamp(in.color[i].w(), 0.f, 1.f));
        else if (name == "light") v.setConstant(light(in.color[i]));
        else if (name == "normal") v = in.normal[i].isZero() ? Vec3(Vec3::Zero()) : Vec3((in.normal[i] + Vec3::Ones()) / 2);
        else v.setConstant(std::clamp(1 - (in.depth[i] - start) / range, 0.f, 1.f));
        out.color[i] = opaque(invert ? Vec3(Vec3::Ones() - v) : v);
    });
    return deliver(c, std::move(out));
}

Geometry text(CookContext& c) {
    Picture out = canvas(c);
    const Vec3 place = c.getVec3("place"), color = toLinear(c.getVec3("color"));
    const std::string& align = c.getString("align");
    const Vec2 center((0.5f + place.x()) * float(out.width), (0.5f - place.y()) * float(out.height));
    const auto letters = drawText(c.getString("text"), out.width, out.height, center, float(c.getFloat("size")) / 100 * float(out.height),
                                  align == "left" ? 0.f : align == "right" ? 1.f : 0.5f);
    if (c.hasInput(0)) out = picture(c, 0);
    const Vec4 ink = opaque(color);
    for (size_t i = 0; i < letters.size(); ++i)
        if (letters[i] > 0) out.color[i] = over(ink * letters[i], out.color[i]);
    return deliver(c, std::move(out));
}

}  // namespace

std::filesystem::path sequenceFile(const std::filesystem::path& path, int frame) {
    std::string name = toUtf8(path.stem());
    if (name.find('#') != std::string::npos) return numberedFile(path, frame);
    const size_t last = name.find_last_of("0123456789");
    if (last == std::string::npos) throw CookError("El nombre no tiene ningún número que cambiar en cada fotograma, como «toma_0001.png»");
    const size_t before = name.find_last_not_of("0123456789", last), first = before == std::string::npos ? 0 : before + 1;
    name.replace(first, last - first + 1, std::string(last - first + 1, '#'));
    return numberedFile(path.parent_path() / fromUtf8(name + toUtf8(path.extension())), frame);
}

uint64_t sequenceStamp(const std::filesystem::path& path) {
    const auto pattern = [](const std::filesystem::path& p) {
        std::string name = toUtf8(p.filename());
        std::erase_if(name, [](char c) { return c == '#' || (c >= '0' && c <= '9'); });
        return name;
    };
    const std::string wanted = pattern(path);
    uint64_t sum = 0;
    std::error_code error;
    for (std::filesystem::directory_iterator it(path.parent_path(), error), end; !error && it != end; it.increment(error)) {
        if (pattern(it->path()) != wanted) continue;
        Hasher h;
        h.add(toUtf8(it->path().filename()));
        h.add(stampOf(it->path()));
        sum += h.value();  // el orden de la carpeta no importa
    }
    return sum;
}

void registerImages(Registry& registry) {
    const auto add = [&](NodeType type) {
        type.category = category::compose;
        registry.add(std::move(type));
    };
    add({.id = "image_load", .label = "Leer imagen", .category = {},
         .description = "Lee una imagen, una secuencia numerada o un vídeo, para componerlos con los renders.", .inputs = {},
         .params = {ParamSpec::imageFile("path", "Archivo").tip("Los vídeos AVI se leen siempre; los MP4, MOV, MKV y WEBM, si está instalado ffmpeg."),
                    ParamSpec::boolean("sequence", "Es una secuencia", false).tip("Lee en cada fotograma la imagen con su número: «toma_0001.png», «toma_0002.png»…"),
                    ParamSpec::integer("shift", "Empieza en el número", 1, 0, 200).limits(0, 1000000).tip("Número de la imagen, o del fotograma del vídeo, que va en el primer fotograma.")},
         .cook = [](CookContext& c) {
             auto path = c.getPath("path");
             if (path.empty()) throw CookError("Elige un archivo");
             if (isVideo(extensionOf(path))) {
                 const int wanted = c.frame() - 1 + c.getInt("shift");
                 const auto video = [&] {
                     try {
                         return playableVideo(path, c.stopToken());
                     } catch (const std::runtime_error&) {
                         c.checkCancelled();
                         throw;
                     }
                 }();
                 const VideoFrame f = readVideoFrame(video, wanted - 1);
                 if (wanted > f.count) c.warn("El vídeo tiene " + std::to_string(f.count) + " fotogramas: a partir de ahí se repite el último");
                 return deliver(c, Picture(f.image));
             }
             if (c.getBool("sequence")) path = sequenceFile(path, c.frame() - 1 + c.getInt("shift"));
             return deliver(c, loadPicture(path));
         },
         .externalKey = [](const CookContext& c) {
             const uint64_t folder = c.getBool("sequence") && !c.getString("path").empty() ? sequenceStamp(c.getPath("path")) : 0;
             Hasher h;
             h.add(filesKey(c, {"path"}));
             h.add(folder);
             return h.value();
         },
         .usesTime = [](const ParamMap& p) { return std::get<bool>(p.at("sequence")) || isVideo(extensionOf(fromUtf8(std::get<std::string>(p.at("path"))))); }});
    add({.id = "image_color", .label = "Fondo de color", .category = {}, .description = "Una imagen de un color, o un degradado de arriba abajo.",
         .inputs = {},
         .params = {widthParam(), heightParam(), colorParam("color", "Color", Vec3(0.18f, 0.35f, 0.62f)), ParamSpec::boolean("gradient", "Degradado", false),
                    colorParam("color_end", "Color de abajo", Vec3(0.85f, 0.75f, 0.62f))},
         .cook = [](CookContext& c) {
             Picture out(c.getInt("width"), c.getInt("height"));
             const Vec3 top = c.getVec3("color"), bottom = c.getBool("gradient") ? c.getVec3("color_end") : top;
             eachPixel(out, [&](int, int y, size_t i) {
                 const float t = (float(y) + 0.5f) / float(out.height);
                 out.color[i] = opaque(toLinear(top * (1 - t) + bottom * t));
             });
             return deliver(c, std::move(out));
         }});
    add({.id = "image_merge", .label = "Componer", .category = {},
         .description = "Junta dos imágenes. El resultado tiene el tamaño de la de detrás; la de delante se centra sobre ella.",
         .inputs = {{"Delante"}, {"Detrás"}, kMask},
         .params = {ParamSpec::choice("mode", "Forma de mezclar", {{"over", "Encima"}, {"add", "Sumar luz"}, {"screen", "Aclarar"}, {"multiply", "Multiplicar"},
                                                                   {"difference", "Diferencia"}, {"inside", "Solo dentro de la de detrás"},
                                                                   {"outside", "Solo fuera de la de detrás"}, {"depth", "Por distancia a la cámara"}}),
                    ParamSpec::real("mix", "Mezcla", 1, 0, 1).limits(0, 1)},
         .cook = merge});
    add({.id = "image_grade", .label = "Corregir color", .category = {}, .description = "Ajusta la luz, el contraste y el color de una imagen.",
         .inputs = {kImage, kMask},
         .params = {ParamSpec::real("exposure", "Exposición", 0, -4, 4).limits(-20, 20), ParamSpec::real("contrast", "Contraste", 1, 0, 2).limits(0, 10),
                    ParamSpec::real("gamma", "Tonos medios", 1, 0.3, 3).limits(0.05, 20), ParamSpec::real("black", "Levantar los negros", 0, -0.2, 0.2).limits(-1, 1),
                    ParamSpec::real("saturation", "Saturación", 1, 0, 2).limits(0, 10), ParamSpec::real("hue", "Girar el tono (grados)", 0, -180, 180),
                    ParamSpec::vector("tint", "Filtro de color", Vec3(1, 1, 1), 0, 2).limits(0, 100)},
         .cook = grade});
    add({.id = "image_blur", .label = "Desenfocar", .category = {}, .description = "Suaviza la imagen.", .inputs = {kImage, kMask}, .params = {sizeParam(2)},
         .cook = [](CookContext& c) {
             const Picture& in = picture(c, 0);
             const auto soft = blurred(in, pixels(c, "size", in), c.stopToken());
             return recolor(c, [&](const Vec4&, size_t i) { return soft[i]; });
         }});
    add({.id = "image_sharpen", .label = "Enfocar", .category = {}, .description = "Realza los bordes y los detalles.", .inputs = {kImage, kMask},
         .params = {sizeParam(0.4, 3), ParamSpec::real("amount", "Intensidad", 0.6, 0, 2).limits(0, 20)},
         .cook = [](CookContext& c) {
             const Picture& in = picture(c, 0);
             const auto soft = blurred(in, pixels(c, "size", in), c.stopToken());
             const auto amount = float(c.getFloat("amount"));
             return recolor(c, [&](const Vec4& v, size_t i) -> Vec4 {
                 Vec4 out = (v + (v - soft[i]) * amount).cwiseMax(0.f);
                 out.w() = v.w();
                 return out;
             });
         }});
    add({.id = "image_glow", .label = "Resplandor", .category = {}, .description = "Las partes más claras derraman su luz alrededor, como en una cámara.",
         .inputs = {kImage, kMask},
         .params = {ParamSpec::real("threshold", "Desde qué brillo", 0.7, 0, 1).limits(0, 1000), sizeParam(6, 20),
                    ParamSpec::real("amount", "Intensidad", 0.6, 0, 2).limits(0, 100), ParamSpec::vector("tint", "Color", Vec3(1, 1, 1), 0, 1).limits(0, 1)},
         .cook = [](CookContext& c) {
             const Picture& in = picture(c, 0);
             Picture bright(in.width, in.height);
             const auto threshold = float(c.getFloat("threshold"));
             eachPixel(in, [&](int, int, size_t i) {
                 const float l = light(in.color[i]);
                 if (l > threshold) bright.color[i] = in.color[i] * ((l - threshold) / l);
             });
             const auto halo = blurred(bright, pixels(c, "size", in), c.stopToken());
             const Vec3 tint = toLinear(c.getVec3("tint")) * float(c.getFloat("amount"));
             return recolor(c, [&](const Vec4& v, size_t i) -> Vec4 {
                 const Vec3 more = halo[i].head<3>().cwiseProduct(tint);
                 return join(v.head<3>() + more, v.w() + (1 - v.w()) * std::min(more.maxCoeff(), 1.f));
             });
         }});
    add({.id = "image_focus", .label = "Enfoque por distancia", .category = {},
         .description = "Desenfoca lo que queda lejos del foco, sin repetir el render. Necesita una imagen de «Renderizar escena», o una foto con «Profundidad (IA)».", .inputs = {kImage, kMask},
         .params = {ParamSpec::real("distance", "Distancia nítida (m)", 5, 0.1, 30).limits(1e-3, 1e6), ParamSpec::real("range", "Margen nítido (m)", 0.5, 0, 5).limits(0, 1e6),
                    sizeParam(2, 6)},
         .cook = [](CookContext& c) {
             const Picture& in = picture(c, 0);
             if (in.depth.empty()) throw CookError("Esta imagen no sabe a qué distancia está cada cosa: solo lo saben las de «Renderizar escena». Para una foto, conecta antes «Profundidad (IA)»");
             const auto soft = focused(in, float(c.getFloat("distance")), float(c.getFloat("range")), pixels(c, "size", in), c.stopToken());
             return recolor(c, [&](const Vec4&, size_t i) { return soft[i]; });
         }});
    add({.id = "image_fog", .label = "Niebla por distancia", .category = {}, .description = "Cubre con un color lo que está lejos de la cámara. Necesita una imagen de «Renderizar escena», o una foto con «Profundidad (IA)».",
         .inputs = {kImage, kMask},
         .params = {ParamSpec::real("start", "Empieza a (m)", 5, 0, 50).limits(0, 1e6), ParamSpec::real("end", "Lo cubre todo a (m)", 40, 0, 200).limits(0, 1e6),
                    colorParam("color", "Color", Vec3(0.75f, 0.8f, 0.86f)), ParamSpec::real("amount", "Intensidad", 1, 0, 1).limits(0, 1)},
         .cook = [](CookContext& c) {
             const Picture& in = picture(c, 0);
             if (in.depth.empty()) throw CookError("Esta imagen no sabe a qué distancia está cada cosa: solo lo saben las de «Renderizar escena». Para una foto, conecta antes «Profundidad (IA)»");
             const auto start = float(c.getFloat("start")), range = std::max(float(c.getFloat("end")) - start, 1e-4f), amount = float(c.getFloat("amount"));
             const Vec4 fog = opaque(toLinear(c.getVec3("color")));
             return recolor(c, [&](const Vec4& v, size_t i) -> Vec4 { return v + (fog * v.w() - v) * (std::clamp((in.depth[i] - start) / range, 0.f, 1.f) * amount); });
         }});
    add({.id = "image_key", .label = "Quitar fondo de color", .category = {}, .description = "Croma: vuelve transparente un fondo verde, azul o rojo, como el de un plató.",
         .inputs = {kImage, kMask},
         .params = {colorParam("color", "Color del fondo", Vec3(0.15f, 0.75f, 0.25f)), ParamSpec::real("tolerance", "Tolerancia", 0.5, 0, 1).limits(0, 1),
                    ParamSpec::real("softness", "Suavidad del borde", 0.3, 0, 1).limits(0, 1),
                    ParamSpec::real("spill", "Quitar el reflejo del fondo", 1, 0, 1).limits(0, 1).tip("El fondo tiñe los bordes y el pelo; esto les devuelve su color.")},
         .cook = key});
    add({.id = "image_transform", .label = "Mover imagen", .category = {}, .description = "Mueve, gira o escala la imagen sin cambiar el tamaño del cuadro.", .inputs = {kImage},
         .params = {ParamSpec::vector("move", "Desplazamiento", Vec3(0, 0, 0), -1, 1).tip("En partes del ancho y del alto. El tercer valor no se usa."),
                    ParamSpec::real("turn", "Giro (grados)", 0, -180, 180), ParamSpec::real("scale", "Escala", 1, 0.1, 3).limits(1e-3, 1000)},
         .cook = transform});
    add({.id = "image_size", .label = "Cambiar tamaño", .category = {}, .description = "Cambia la resolución de la imagen.", .inputs = {kImage},
         .params = {widthParam(), heightParam(),
                    ParamSpec::choice("fit", "Si no coincide la forma", {{"whole", "Entera, con bordes"}, {"fill", "Llenar, recortando"}, {"stretch", "Estirar"}})},
         .cook = resize});
    add({.id = "image_shape", .label = "Máscara", .category = {},
         .description = "Dibuja una forma blanca para limitar otro nodo: solo actúa donde la máscara es clara. Toma el tamaño de la imagen conectada.",
         .inputs = {{"Tamaño", true}},
         .params = {ParamSpec::choice("shape", "Forma", {{"ellipse", "Elipse"}, {"rectangle", "Rectángulo"}, {"gradient", "Degradado"}}),
                    ParamSpec::vector("center", "Centro", Vec3(0, 0, 0), -0.5, 0.5).tip("Desde el centro, en partes del ancho y del alto. El tercer valor no se usa."),
                    ParamSpec::vector("size", "Ancho y alto", Vec3(0.8f, 0.8f, 0), 0, 2).tip("En partes del alto de la imagen. El tercer valor no se usa."),
                    ParamSpec::real("turn", "Giro (grados)", 0, -180, 180), ParamSpec::real("softness", "Suavidad del borde", 0.3, 0, 1).limits(0, 10),
                    ParamSpec::boolean("invert", "Al revés", false), widthParam(), heightParam()},
         .cook = shape});
    add({.id = "image_layer", .label = "Ver una capa", .category = {}, .description = "Saca la opacidad, la distancia o la forma como imagen. También sirve de máscara.",
         .inputs = {kImage},
         .params = {ParamSpec::choice("layer", "Capa", {{"alpha", "Opacidad"}, {"depth", "Distancia a la cámara"}, {"normal", "Hacia dónde mira"}, {"light", "Brillo"}}),
                    ParamSpec::real("start", "Blanco a (m)", 1, 0, 50).limits(0, 1e6).tip("Para la distancia."), ParamSpec::real("end", "Negro a (m)", 20, 0, 100).limits(0, 1e6).tip("Para la distancia."),
                    ParamSpec::boolean("invert", "Al revés", false)},
         .cook = layer});
    add({.id = "image_text", .label = "Texto", .category = {}, .description = "Escribe sobre la imagen conectada o, si no hay ninguna, sobre un fondo transparente.",
         .inputs = {{"Detrás", true}},
         .params = {ParamSpec::text("text", "Texto", "Título"), ParamSpec::real("size", "Altura de la letra (% del alto)", 10, 1, 40).limits(0.1, 100),
                    colorParam("color", "Color", Vec3(1, 1, 1)),
                    ParamSpec::vector("place", "Lugar", Vec3(0, 0, 0), -0.5, 0.5).tip("Desde el centro, en partes del ancho y del alto. El tercer valor no se usa."),
                    ParamSpec::choice("align", "Alineación", {{"center", "Centro"}, {"left", "Izquierda"}, {"right", "Derecha"}}), widthParam(), heightParam()},
         .cook = text});
    ParamSpec file = ParamSpec::file("path", "Archivo", ParamType::FileSave);
    file.image = true;
    add({.id = "image_write", .label = "Guardar imagen", .category = {}, .description = "Guarda la imagen en PNG, JPG, HDR o EXR. También una por fotograma, desde el menú Archivo.",
         .inputs = {kImage}, .params = {file}, .cook = [](CookContext& c) { return deliver(c, picture(c, 0)); }, .exportsFile = true});
}

}  // namespace ff::nodes
