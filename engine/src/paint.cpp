#include "ff/paint.h"

#include "ff/node_type.h"
#include "parallel.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace ff {
namespace {

constexpr size_t kMostNumbers = 50'000'000;

std::string_view word(std::string_view& line) {
    line.remove_prefix(std::min(line.find_first_not_of(" \t\r"), line.size()));
    const std::string_view out = line.substr(0, std::min(line.find_first_of(" \t\r"), line.size()));
    line.remove_prefix(out.size());
    return out;
}

void append(std::string& out, float v, float step) {
    char buffer[32];
    // Se redondea a lo que se nota: el proyecto ocupa la tercera parte.
    const double rounded = std::round(double(v) / double(step)) * double(step);
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, rounded, std::chars_format::general, 6);
    out += ' ';
    if (error == std::errc()) out.append(buffer, end);
    else out += '0';
}

/// Distancia al cuadrado de un punto a un tramo, y lugar del tramo de 0 a 1.
std::pair<float, float> toSegment(const Vec3& p, const Vec3& a, const Vec3& b) {
    const Vec3 side = b - a;
    const float length2 = side.squaredNorm();
    const float t = length2 > 0 ? std::clamp((p - a).dot(side) / length2, 0.f, 1.f) : 0.f;
    return {(p - a - side * t).squaredNorm(), t};
}

}  // namespace

std::vector<float> Stroke::weights(const std::vector<Vec3>& places, const std::vector<Vec3>& normals) const {
    std::vector<float> out(places.size(), 0.f);
    if (dabs.empty() || !(radius > 0)) return out;
    const size_t count = std::max<size_t>(dabs.size() - 1, 1);
    const auto endOf = [&](size_t i) -> const Dab& { return dabs[std::min(i + 1, dabs.size() - 1)]; };
    std::vector<Bounds> boxes(count);
    for (size_t i = 0; i < count; ++i) {
        boxes[i].expand(dabs[i].place);
        boxes[i].expand(endOf(i).place);
    }
    const BoxTree tree(boxes);
    const auto at = [&](const Vec3& p, const Vec3& n) {
        float best = radius * radius;
        int32_t found = -1;
        float along = 0;
        tree.visitNear(p, best, [&](int32_t first, int32_t last, float& limit) {
            for (int32_t k = first; k < last; ++k) {
                const int32_t i = tree.order()[size_t(k)];
                const auto [d2, t] = toSegment(p, dabs[size_t(i)].place, endOf(size_t(i)).place);
                // Con la misma distancia gana siempre el mismo tramo.
                if (d2 < limit || (d2 == limit && found >= 0 && i < found)) limit = d2, found = i, along = t;
            }
        });
        if (found < 0) return 0.f;
        const Vec3 facing = dabs[size_t(found)].normal * (1 - along) + endOf(size_t(found)).normal * along;
        const float side = std::clamp(n.dot(facing) * 4, 0.f, 1.f);
        const float hard = std::clamp(hardness, 0.f, 1.f), d = std::sqrt(best) / radius;
        const float k = d <= hard ? 1.f : 1 - (d - hard) / (1 - hard);
        return k * k * (3 - 2 * k) * side;
    };
    parallelFor(places.size(), 512, [&](size_t i) {
        out[i] = at(places[i], normals[i]);
        if (mirror < 0) return;
        Vec3 p = places[i], n = normals[i];
        p[mirror] = -p[mirror];
        n[mirror] = -n[mirror];
        out[i] = std::max(out[i], at(p, n));
    });
    return out;
}

std::vector<Stroke> parseStrokes(std::string_view text) {
    std::vector<Stroke> out;
    size_t row = 0, total = 0;
    while (!text.empty()) {
        ++row;
        const size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const auto wrong = [&] { throw CookError("No se entiende la línea " + std::to_string(row) + " de la pintura"); };
        const std::string_view kind = word(line);
        if (kind.empty()) continue;
        Stroke s;
        if (kind.front() == '-') s.erase = true;
        else if (kind.front() != '+') wrong();
        if (kind.size() == 2 && kind[1] >= 'x' && kind[1] <= 'z') s.mirror = kind[1] - 'x';
        else if (kind.size() != 1) wrong();
        std::vector<float> numbers;
        for (std::string_view w = word(line); !w.empty(); w = word(line)) {
            float v = 0;
            const auto [stop, error] = std::from_chars(w.data(), w.data() + w.size(), v);
            if (error != std::errc() || stop != w.data() + w.size() || !std::isfinite(v) || std::abs(v) > 1e9f) wrong();
            if (++total > kMostNumbers) throw CookError("Hay demasiada pintura");
            numbers.push_back(v);
        }
        if (numbers.size() < 12 || numbers.size() % 6 != 0 || !(numbers[0] > 0)) wrong();
        s.radius = numbers[0];
        s.strength = std::clamp(numbers[1], 0.f, 1.f);
        s.hardness = std::clamp(numbers[2], 0.f, 1.f);
        const auto vector = [&](size_t i) { return Vec3(numbers[i], numbers[i + 1], numbers[i + 2]); };
        s.color = vector(3).cwiseMax(0.f).cwiseMin(1.f);
        for (size_t i = 6; i < numbers.size(); i += 6) s.dabs.push_back({vector(i), vector(i + 3)});
        out.push_back(std::move(s));
    }
    return out;
}

std::string strokeText(const Stroke& s) {
    std::string out(1, s.erase ? '-' : '+');
    if (s.mirror >= 0) out += char('x' + s.mirror);
    const float fine = std::max(s.radius / 200, 1e-7f);
    append(out, s.radius, fine);
    append(out, s.strength, 0.001f);
    append(out, s.hardness, 0.001f);
    for (int k = 0; k < 3; ++k) append(out, s.color[k], 0.001f);
    for (const Stroke::Dab& d : s.dabs) {
        for (int k = 0; k < 3; ++k) append(out, d.place[k], fine);
        for (int k = 0; k < 3; ++k) append(out, d.normal[k], 0.01f);
    }
    return out + '\n';
}

SurfacePicker::SurfacePicker(const Geometry& g) : places_(g.positions()), tris_(triangulate(g).tris) {
    if (const auto* rest = g.points.find<Vec3>(attr::rest)) rest_ = *rest;
    tree_ = Bvh(places_, tris_);
}

std::optional<SurfacePicker::Hit> SurfacePicker::pick(const Ray& ray) const {
    const RayHit hit = tree_.closest(ray);
    if (!hit) return {};
    const Triangle& t = tris_[size_t(hit.triangle)];
    const auto mixed = [&](const std::vector<Vec3>& p) {
        return Vec3(p[size_t(t[0])] * (1 - hit.u - hit.v) + p[size_t(t[1])] * hit.u + p[size_t(t[2])] * hit.v);
    };
    const auto normalOf = [&](const std::vector<Vec3>& p) {
        return Vec3((p[size_t(t[1])] - p[size_t(t[0])]).cross(p[size_t(t[2])] - p[size_t(t[0])]).normalized());
    };
    const std::vector<Vec3>& rest = rest_.empty() ? places_ : rest_;
    Hit out{{mixed(rest), normalOf(rest)}, mixed(places_)};
    // Si se ve por detrás, se pinta la cara de detrás: es la única que hay.
    if (!out.dab.place.allFinite() || !out.dab.normal.allFinite()) return {};
    return out;
}

std::string boneAttribute(int bone) { return "bone_" + std::to_string(bone); }

Geometry withMaskColors(const Geometry& g, std::string_view attribute) {
    Geometry out = g;
    const auto* values = g.points.find<float>(attribute);
    std::vector<Vec3> color(g.pointCount(), Vec3(0.10f, 0.16f, 0.42f));
    if (values)
        for (size_t i = 0; i < color.size(); ++i) {
            const float v = std::isfinite((*values)[i]) ? std::clamp((*values)[i], 0.f, 1.f) : 0.f;
            // Azul, verde, amarillo y rojo, como un mapa de calor.
            const auto hill = [&](float center) { return std::clamp(1.5f - std::abs(v * 3 - center), 0.f, 1.f); };
            color[i] = Vec3(hill(3), hill(1.9f), hill(0.4f)) * 0.8f + Vec3(0.05f, 0.08f, 0.1f);
        }
    out.points.edit<Vec3>(attr::paint) = std::move(color);
    std::ranges::fill(out.points.edit<float>(attr::paintAmount), 1.f);
    return out;
}

}  // namespace ff
