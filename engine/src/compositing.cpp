#include "compositing.h"

#include <tbb/parallel_for.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_truetype.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace ff {

namespace fonts {
extern const unsigned char kFont[];
}

std::vector<Vec4> blurred(const Picture& p, float radius, const std::stop_token& stop) {
    const float sigma = radius / 2;
    if (!(sigma > 0.05f)) return p.color;
    const int reach = std::max(int(std::ceil(sigma * 3)), 1);
    std::vector<float> kernel(size_t(2 * reach + 1));
    float total = 0;
    for (int i = -reach; i <= reach; ++i) total += kernel[size_t(i + reach)] = std::exp(-float(i * i) / (2 * sigma * sigma));
    for (float& k : kernel) k /= total;
    std::vector<Vec4> across(p.color.size()), out(p.color.size());
    tbb::parallel_for(0, p.height, [&](int y) {
        if (stop.stop_requested()) return;
        const Vec4* row = &p.color[p.index(0, y)];
        for (int x = 0; x < p.width; ++x) {
            Vec4 sum = Vec4::Zero();
            for (int i = -reach; i <= reach; ++i) sum += row[std::clamp(x + i, 0, p.width - 1)] * kernel[size_t(i + reach)];
            across[p.index(x, y)] = sum;
        }
    });
    // Por filas enteras, para recorrer la memoria en orden.
    tbb::parallel_for(0, p.height, [&](int y) {
        if (stop.stop_requested()) return;
        Vec4* row = &out[p.index(0, y)];
        std::fill(row, row + p.width, Vec4::Zero());
        for (int i = -reach; i <= reach; ++i) {
            const Vec4* from = &across[p.index(0, std::clamp(y + i, 0, p.height - 1))];
            const float k = kernel[size_t(i + reach)];
            for (int x = 0; x < p.width; ++x) row[x] += from[x] * k;
        }
    });
    return out;
}

std::vector<Vec4> focused(const Picture& p, float distance, float range, float radius, const std::stop_token& stop) {
    // Tamaño de la mancha en la que se convierte cada punto.
    std::vector<float> spot(p.color.size());
    for (size_t i = 0; i < spot.size(); ++i) {
        const float d = p.depth[i];
        spot[i] = radius * (std::isfinite(d) ? std::clamp((std::abs(d - distance) - range) / std::max(d, 1e-4f), 0.f, 1.f) : 1.f);
    }
    constexpr int kTaps = 64;
    std::array<Vec2, kTaps> disc;
    for (int i = 0; i < kTaps; ++i) {
        const float r = std::sqrt((float(i) + 0.5f) / kTaps), t = float(i) * 2.3999632f;
        disc[size_t(i)] = Vec2(r * std::cos(t), r * std::sin(t));
    }
    std::vector<Vec4> out(p.color.size());
    tbb::parallel_for(0, p.height, [&](int y) {
        if (stop.stop_requested()) return;
        for (int x = 0; x < p.width; ++x) {
            const size_t i = p.index(x, y);
            const auto pick = [&](const Vec2& offset) {
                return p.index(std::clamp(x + int(std::lround(offset.x())), 0, p.width - 1), std::clamp(y + int(std::lround(offset.y())), 0, p.height - 1));
            };
            const float own = spot[i], depth = p.depth[i];
            Vec4 sum = p.color[i];
            float weight = 1;
            if (own > 0.5f)
                for (const Vec2& t : disc) {
                    const size_t j = pick(t * own);
                    // Algo nítido y más cercano no se extiende sobre el fondo borroso.
                    if (p.depth[j] < depth && spot[j] + 0.5f < t.norm() * own) continue;
                    sum += p.color[j];
                    ++weight;
                }
            sum /= weight;
            // Lo que está delante y desenfocado sí invade a lo que tiene detrás.
            Vec4 front = Vec4::Zero();
            float cover = 0;
            for (const Vec2& t : disc) {
                const size_t j = pick(t * radius);
                if (!(p.depth[j] < depth * 0.95f) || spot[j] < 0.5f || spot[j] < t.norm() * radius) continue;
                const float share = radius * radius / (spot[j] * spot[j]) / kTaps;
                front += p.color[j] * share;
                cover += share;
            }
            out[i] = cover > 0 ? Vec4(sum * (1 - std::min(cover, 1.f)) + front / std::max(cover, 1.f)) : sum;
        }
    });
    return out;
}

Picture resampled(const Picture& p, int width, int height, const Eigen::Matrix2f& matrix, const Vec2& offset, const std::stop_token& stop) {
    Picture out(width, height);
    const float inf = std::numeric_limits<float>::infinity();
    if (!p.depth.empty()) out.depth.assign(out.color.size(), inf);
    // Al reducir, cada píxel promedia varios del original.
    const int nx = std::clamp(int(std::ceil(matrix.col(0).norm() - 1e-3f)), 1, 16), ny = std::clamp(int(std::ceil(matrix.col(1).norm() - 1e-3f)), 1, 16);
    const Vec2 size(float(p.width), float(p.height));
    // Píxeles del original que separan dos lecturas: el borde se suaviza en ese ancho.
    const Vec2 step = (matrix.cwiseAbs() * Vec2(1.f / float(nx), 1.f / float(ny))).cwiseMax(1e-6f);
    tbb::parallel_for(0, height, [&](int y) {
        if (stop.stop_requested()) return;
        for (int x = 0; x < width; ++x) {
            Vec4 sum = Vec4::Zero();
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i) {
                    const Vec2 at = matrix * Vec2(float(x) + (float(i) + 0.5f) / float(nx), float(y) + (float(j) + 0.5f) / float(ny)) + offset;
                    const Vec2 inside = (at.cwiseMin(size - at).cwiseQuotient(step).array() + 0.5f).matrix().cwiseMax(0.f).cwiseMin(1.f);
                    // Los decimales que se pierden al calcular no cuentan como borde.
                    const float cover = inside.x() * inside.y() > 0.999f ? 1.f : inside.x() * inside.y();
                    if (!(cover > 0)) continue;
                    const float u = std::clamp(at.x() - 0.5f, 0.f, size.x() - 1), v = std::clamp(at.y() - 0.5f, 0.f, size.y() - 1);
                    const int x0 = int(u), y0 = int(v), x1 = std::min(x0 + 1, p.width - 1), y1 = std::min(y0 + 1, p.height - 1);
                    const float fx = u - float(x0), fy = v - float(y0);
                    sum += ((p.at(x0, y0) * (1 - fx) + p.at(x1, y0) * fx) * (1 - fy) + (p.at(x0, y1) * (1 - fx) + p.at(x1, y1) * fx) * fy) * cover;
                }
            out.at(x, y) = sum / float(nx * ny);
            if (out.depth.empty()) continue;
            const Vec2 at = matrix * Vec2(float(x) + 0.5f, float(y) + 0.5f) + offset;
            if ((at.array() >= 0).all() && (at.array() < size.array()).all()) out.depth[out.index(x, y)] = p.depth[p.index(int(at.x()), int(at.y()))];
        }
    });
    return out;
}

namespace {

/// Siguiente letra de un texto UTF-8. Lo que no se entiende sale como «�».
int nextLetter(std::string_view text, size_t& i) {
    const auto lead = static_cast<unsigned char>(text[i++]);
    if (lead < 0x80) return lead;
    const int more = lead >= 0xf0 && lead < 0xf8 ? 3 : lead >= 0xe0 && lead < 0xf0 ? 2 : lead >= 0xc2 && lead < 0xe0 ? 1 : 0;
    if (!more) return 0xfffd;
    int code = lead & (0x3f >> more);
    for (int k = 0; k < more; ++k) {
        if (i >= text.size() || (static_cast<unsigned char>(text[i]) & 0xc0) != 0x80) return 0xfffd;
        code = (code << 6) | (static_cast<unsigned char>(text[i++]) & 0x3f);
    }
    return code;
}

}  // namespace

std::vector<float> drawText(std::string_view text, int width, int height, const Vec2& center, float size, float align) {
    std::vector<float> out(size_t(width) * size_t(height), 0.f);
    stbtt_fontinfo font;
    if (!(size >= 1) || !stbtt_InitFont(&font, fonts::kFont, 0)) return out;
    const float scale = stbtt_ScaleForPixelHeight(&font, size);
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &gap);

    struct Line {
        std::vector<std::pair<int, float>> glyphs;  ///< (letra, lugar)
        float width = 0;
    };
    std::vector<Line> lines(1);
    int previous = 0;
    for (size_t i = 0; i < text.size();) {
        const int code = nextLetter(text, i);
        if (code == '\n') {
            lines.emplace_back();
            previous = 0;
            continue;
        }
        if (code < 32) continue;
        const int glyph = stbtt_FindGlyphIndex(&font, code);
        Line& line = lines.back();
        if (previous) line.width += float(stbtt_GetGlyphKernAdvance(&font, previous, glyph)) * scale;
        line.glyphs.emplace_back(glyph, line.width);
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&font, glyph, &advance, &bearing);
        line.width += float(advance) * scale;
        previous = glyph;
    }
    float widest = 0;
    for (const Line& l : lines) widest = std::max(widest, l.width);
    const float pitch = size * 1.15f;
    std::vector<unsigned char> bitmap;
    for (size_t n = 0; n < lines.size(); ++n) {
        const float left = center.x() - widest / 2 + (widest - lines[n].width) * align;
        const float base = center.y() + (float(n) - float(lines.size()) / 2) * pitch + (pitch + float(ascent + descent) * scale) / 2;
        for (const auto& [glyph, place] : lines[n].glyphs) {
            const float x = left + place, fx = x - std::floor(x), fy = base - std::floor(base);
            if (!(x > -4 * size && x < float(width) + size && base > -size && base < float(height) + 2 * size)) continue;
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            stbtt_GetGlyphBitmapBoxSubpixel(&font, glyph, scale, scale, fx, fy, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w <= 0 || h <= 0) continue;
            bitmap.assign(size_t(w) * size_t(h), 0);
            stbtt_MakeGlyphBitmapSubpixel(&font, bitmap.data(), w, h, w, scale, scale, fx, fy, glyph);
            const int px = int(std::floor(x)) + x0, py = int(std::floor(base)) + y0;
            for (int v = std::max(0, -py); v < std::min(h, height - py); ++v)
                for (int u = std::max(0, -px); u < std::min(w, width - px); ++u) {
                    float& target = out[size_t(py + v) * size_t(width) + size_t(px + u)];
                    target = std::max(target, float(bitmap[size_t(v) * size_t(w) + size_t(u)]) / 255);
                }
        }
    }
    return out;
}

}  // namespace ff
