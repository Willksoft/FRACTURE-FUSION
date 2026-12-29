#include "ff/render/film_renderer.h"

#include "ff/ai.h"
#include "ff/attributes.h"
#include "film_look.h"
#include "light_tracer.h"

#include <tbb/blocked_range.h>
#include <tbb/enumerable_thread_specific.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace ff {
namespace {

constexpr float kInfinite = std::numeric_limits<float>::infinity();

struct Recipe {
    int step;        ///< Lado del cuadro de píxeles que comparten luz.
    int samples;     ///< Muestras de cada uno por fotograma.
    int fresh;       ///< Veces más en lo que se ve por primera vez.
    int bounces;
    int edges;       ///< Rayos por píxel para los bordes y las imágenes.
    float remember;  ///< Fotogramas que se promedian donde todo está quieto.
    float follow;    ///< Los mismos cerca de lo que se mueve, donde cambian las sombras.
};

Recipe recipeOf(FilmQuality q) {
    switch (q) {
        case FilmQuality::Draft: return {2, 2, 4, 5, 3, 14, 5};
        case FilmQuality::Cinema: return {1, 12, 3, 8, 0, 10, 3};
        default: return {1, 3, 4, 6, 12, 12, 4};
    }
}

/// Cámara de un fotograma, para saber en qué píxel caía cada lugar.
struct View {
    Vec3 eye = Vec3::Zero(), right = Vec3::UnitX(), up = Vec3::UnitY(), forward = Vec3::UnitZ();
    float scale = 1;
    int width = 1, height = 1;

    /// Falso si queda detrás.
    bool place(const Vec3& from, Vec2& out) const {
        const float z = from.dot(forward);
        if (!(z > 1e-6f)) return false;
        const float sx = from.dot(right) / (z * scale), sy = from.dot(up) / (z * scale);
        out = Vec2((sx * float(height) + float(width)) / 2, (1 - sy) * float(height) / 2);
        return out.allFinite();
    }
};

/// Lo que se ve en cada píxel, o en cada cuadro de píxeles.
struct Layers {
    int width = 0, height = 0;
    std::vector<Vec3> light;    ///< Sin el color de la superficie.
    std::vector<Vec3> albedo, normal;
    std::vector<float> depth;   ///< Metros; infinito en el cielo.
    std::vector<float> count;   ///< Muestras que hay detrás de `light`.
    std::vector<float> blur;    ///< Radio del desenfoque, en píxeles de estas capas.
    std::vector<uint8_t> soft;  ///< Desenfocado: también se promedian el color y la forma.

    void resize(int w, int h) {
        width = w, height = h;
        const size_t n = size_t(w) * size_t(h);
        light.assign(n, Vec3::Zero());
        albedo = normal = light;
        depth.assign(n, kInfinite);
        count.assign(n, 0);
        soft.assign(n, 0);
        blur.assign(n, 0);
    }
    size_t index(int x, int y) const { return size_t(y) * size_t(width) + size_t(x); }
};

float smooth(float v, float low, float high) {
    const float t = std::clamp((v - low) / (high - low), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

}  // namespace

std::optional<FilmQuality> filmQualityNamed(std::string_view name) {
    for (const auto q : {FilmQuality::Draft, FilmQuality::Normal, FilmQuality::Cinema})
        if (name == filmQualityName(q)) return q;
    return {};
}

const char* filmQualityName(FilmQuality q) { return q == FilmQuality::Draft ? "borrador" : q == FilmQuality::Cinema ? "cine" : "normal"; }

struct FilmRenderer::Impl {
    FilmOptions options;
    Recipe recipe;
    Stats stats;
    std::unique_ptr<LightTracer> before;
    View old;
    std::unique_ptr<LightCache> cache;
    Layers past;                 ///< Luz acumulada hasta el fotograma anterior.
    std::vector<Vec3> shown;     ///< La misma luz, ya limpia.
    uint32_t number = 0;         ///< Fotogramas dibujados desde el corte.
    uint64_t seed = 0;

    explicit Impl(const FilmOptions& o) : options(o), recipe(recipeOf(o.quality)) {
        if (o.width < 16 || o.height < 16 || o.width > 8192 || o.height > 8192) throw std::invalid_argument("El tamaño de la película debe estar entre 16 y 8192 píxeles");
        if (!(o.fps > 0)) options.fps = 24;
    }

    void cut() {
        before.reset();
        cache.reset();
        past = {};
        shown.clear();
        number = 0;
    }

    static View viewOf(const LightTracer& t, int w, int h) { return {t.eye, t.right, t.up, t.forward, t.scaleY, w, h}; }

    /// Dónde estaba un lugar en el fotograma anterior.
    Vec3 pastPoint(const LightTracer& t, const FirstSeen& s, bool same, const std::vector<Vec3>* speed) const {
        if (s.triangle >= 0) {
            const Triangle& tri = t.tris[size_t(s.triangle)];
            const auto blend = [&](const std::vector<Vec3>& p) { return Vec3(p[size_t(tri[0])] * (1 - s.u - s.v) + p[size_t(tri[1])] * s.u + p[size_t(tri[2])] * s.v); };
            if (same) return blend(before->positions);
            if (speed) return s.point - blend(*speed) / float(options.fps);
        } else if (s.ball >= 0) {
            const auto& ball = t.balls[size_t(s.ball)];
            if (before && before->positions.size() == t.positions.size()) return s.point - ball.center + before->positions[size_t(ball.point)];
            if (speed) return s.point - (*speed)[size_t(ball.point)] / float(options.fps);
        }
        return s.point;
    }

    /// Luz acumulada en ese lugar de la imagen anterior. Devuelve lo fiable que es, de 0 a 1.
    float recall(const Vec2& at, float depth, const Vec3& normal, Vec3& light, Vec3& clean, float& count, Vec3& albedo, Vec3& shape) const {
        const float x = at.x() / float(recipe.step) - 0.5f, y = at.y() / float(recipe.step) - 0.5f;
        if (!(x > -1 && y > -1 && x < float(past.width) && y < float(past.height))) return 0;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float a = x - float(x0), b = y - float(y0);
        light = clean = albedo = shape = Vec3::Zero();
        count = 0;
        float total = 0;
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const int u = x0 + i, v = y0 + j;
                if (u < 0 || v < 0 || u >= past.width || v >= past.height) continue;
                const float w = (i ? a : 1 - a) * (j ? b : 1 - b);
                const size_t k = past.index(u, v);
                if (w < 0.002f || past.count[k] <= 0) continue;
                if (std::isinf(depth) != std::isinf(past.depth[k])) continue;
                if (!std::isinf(depth) && (std::abs(past.depth[k] - depth) > 0.03f * depth * float(recipe.step) || past.normal[k].dot(normal) < 0.6f * past.normal[k].norm())) continue;
                light += past.light[k] * w;
                total += w;
                clean += shown[k] * w;
                albedo += past.albedo[k] * w;
                shape += past.normal[k] * w;
                count += past.count[k] * w;
            }
        if (total < 0.05f) return 0;
        light /= total, clean /= total, albedo /= total, shape /= total, count /= total;
        return std::min(total, 1.f);
    }

    Image frame(const std::shared_ptr<const Geometry>& geometry, const OrbitCamera& camera, const std::stop_token& stop) {
        using Clock = std::chrono::steady_clock;
        auto last = Clock::now();
        const auto lap = [&] {
            const auto now = Clock::now();
            const double s = std::chrono::duration<double>(now - last).count();
            last = now;
            return s;
        };
        const auto check = [&] {
            if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el render");
        };
        stats = {};
        const int width = options.width, height = options.height, step = recipe.step;
        auto made = std::make_unique<LightTracer>(*geometry, camera, width, height, false);
        LightTracer& t = *made;
        const View view = viewOf(t, width, height);
        if (before) {
            // Un salto de la cámara es otro plano.
            const float moved = (view.eye - old.eye).norm();
            if (view.forward.dot(old.forward) < 0.9f || moved > 0.25f * std::max(t.focus, 0.3f) || std::abs(view.scale - old.scale) > 0.2f * old.scale ||
                before->environment != t.environment)
                cut();
        }
        const bool same = before && before->tris == t.tris && before->positions.size() == t.positions.size();
        std::vector<Vec3> places;
        if (same) places = before->positions;
        t.prepare(before.get());
        const auto* speed = geometry->points.find<Vec3>(attr::velocity);
        if (!cache) cache = std::make_unique<LightCache>(t.eye);
        cache->setEye(t.eye);
        const float pixel = 2 * t.scaleY / float(height);
        TraceOptions rule{.bounces = recipe.bounces, .cache = cache.get(), .spread = nullptr, .pixel = pixel, .limit = 3.2f / t.brightness};
        check();
        if (number == 0) warm(t, rule, stop);
        stats.prepare = lap();

        // ---- Luz nueva, y la de antes en su nuevo sitio
        const int w = (width + step - 1) / step, h = (height + step - 1) / step;
        Layers now;
        now.resize(w, h);
        std::vector<Vec3> kept(now.light.size(), Vec3::Zero()), clean = kept, keptAlbedo = kept, keptNormal = kept;
        std::vector<float> keptCount(now.light.size(), 0), trust = keptCount;
        std::vector<Vec2> motion(size_t(width) * size_t(height), Vec2::Zero());
        std::vector<Vec2> flow(now.light.size(), Vec2::Zero());
        std::vector<uint8_t> alive(now.light.size(), 0);  // se mueve por sí mismo, no solo por la cámara
        tbb::enumerable_thread_specific<std::pair<double, double>> work;
        const bool lens = t.scene.aperture > 0;
        const uint32_t start = number * uint32_t(recipe.samples);
        tbb::parallel_for(tbb::blocked_range<int>(0, h, 2), [&](const tbb::blocked_range<int>& rows) {
            auto& [spent, known] = work.local();
            for (int y = rows.begin(); y < rows.end(); ++y) {
                if (stop.stop_requested()) return;
                for (int x = 0; x < w; ++x) {
                    const size_t i = now.index(x, y);
                    const float cx = (float(x) + 0.5f) * float(step), cy = (float(y) + 0.5f) * float(step);
                    Dice dice(i ^ (seed << 32), uint64_t(number) * 64 + 1);
                    FirstSeen first;
                    PixelSample seen;
                    // El centro del píxel, sin desenfoque, dice qué superficie es y de dónde viene.
                    const Ray middle = t.straightRay(cx, cy);
                    TraceOptions look = rule;
                    look.only = lens;
                    look.cut = cutOf(i, 0);
                    const Spread zero(i, start);
                    look.spread = &zero;
                    const Vec3 center = t.trace(middle, dice, seen, look, &first);
                    const float depth = first.found ? seen.depth : kInfinite;
                    float blur = 0;
                    if (lens) {
                        const float z = first.found ? (first.point - t.eye).dot(t.forward) : 1e6f;
                        blur = t.scene.aperture * std::abs(1 - t.focus / std::max(z, 1e-4f)) / (t.focus * pixel);
                    }
                    const bool soft = blur > 0.4f;
                    Vec2 from(cx, cy);
                    float sure = 0;
                    if (number > 0) {
                        Vec3 to = middle.direction;
                        float expected = kInfinite;
                        if (first.found) {
                            const Vec3 was = same && first.triangle >= 0 ? pastTriangle(t, first, places) : pastPoint(t, first, false, speed);
                            alive[i] = (was - first.point).norm() > 0.1f * float(step) * pixel * depth;
                            to = was - old.eye;
                            expected = to.norm();
                        }
                        if (old.place(to, from)) sure = recall(from, expected, seen.normal, kept[i], clean[i], keptCount[i], keptAlbedo[i], keptNormal[i]);
                        else from = Vec2(cx, cy);
                    }
                    flow[i] = Vec2(cx, cy) - from;
                    // Al llevar el grano de un sitio a otro se estira y la limpieza lo toma por dibujo.
                    // En lo que se mueve se parte de la luz ya limpia.
                    if (sure > 0) kept[i] = mix(clean[i], kept[i], std::exp(-4 * flow[i].norm() / float(step)));
                    known += sure > 0;
                    // Más muestras donde no se sabe nada; las mismas, repartidas de otra forma, en lo demás.
                    const bool nothing = !(sure > 0) || keptCount[i] < float(recipe.samples);
                    const int samples = recipe.samples * (nothing ? recipe.fresh : 1);
                    Vec3 light = Vec3::Zero(), albedo = Vec3::Zero(), normal = Vec3::Zero();
                    int empty = 0;
                    Vec3 solid = Vec3::Zero(), paint = Vec3::Zero();  // sin las muestras que dan al cielo
                    bool uneven = false;
                    const auto count = [&](const Vec3& c, const PixelSample& one) {
                        const Vec3 real = c.allFinite() ? c : Vec3(Vec3::Zero());
                        light += step > 1 ? Vec3(real.cwiseQuotient(one.albedo.cwiseMax(0.01f))) : real;
                        albedo += one.albedo;
                        if (one.normal.allFinite()) normal += one.normal;
                        if (one.alpha > 0) solid += real, paint += one.albedo;
                        else ++empty;
                        // Un borde o un dibujo fino, según el centro del píxel.
                        uneven = uneven || (one.alpha > 0) != first.found || one.normal.dot(seen.normal) < 0.5f * seen.normal.squaredNorm() ||
                                 std::abs(one.depth - seen.depth) > 0.05f * seen.depth || (one.albedo - seen.albedo).cwiseAbs().maxCoeff() > 0.25f;
                    };
                    if (!lens) count(center, seen);
                    for (int s = lens ? 0 : 1; s < samples; ++s) {
                        Dice die(i ^ (seed << 32), uint64_t(number) * 64 + 2 + uint64_t(s));
                        const Spread spread(i, start + uint32_t(s));
                        TraceOptions r = rule;
                        r.spread = &spread;
                        // Los mismos sitios en todos los fotogramas: lo que está quieto no tiembla. En lo
                        // desenfocado cambian, porque ahí se promedia todo.
                        const int place = soft ? int(number % 64) * recipe.samples + s : s;
                        const float ox = offset(place, 0.7548776662f), oy = offset(place, 0.5698402910f);
                        r.cut = cutOf(i, place);
                        PixelSample one;
                        const float px = (float(x) + ox) * float(step), py = (float(y) + oy) * float(step);
                        const Vec3 c = t.trace(soft ? t.cameraRay(px, py, die) : t.straightRay(px, py), die, one, r);
                        count(c, one);
                    }
                    spent += samples;
                    int seenTimes = samples;
                    if (step == 1 && uneven && !soft && empty < samples) {
                        // Los bordes necesitan más rayos que la luz; estos son baratos, porque no rebotan.
                        const Vec3 lit = solid.cwiseQuotient(paint.cwiseMax(0.01f));
                        for (; seenTimes < recipe.edges; ++seenTimes) {
                            Dice die(i, 0x700 + uint64_t(seenTimes));
                            TraceOptions r = rule;
                            r.only = true;
                            r.cut = cutOf(i, seenTimes);
                            PixelSample one;
                            const Vec3 own = t.trace(t.straightRay(float(x) + offset(seenTimes, 0.7548776662f), float(y) + offset(seenTimes, 0.5698402910f)), die, one, r);
                            light += one.alpha > 0 ? Vec3(one.albedo.cwiseProduct(lit)) : own;
                            albedo += one.albedo;
                            normal += one.normal;
                        }
                    }
                    now.albedo[i] = albedo / float(seenTimes);
                    now.normal[i] = normal / float(seenTimes);
                    now.light[i] = step > 1 ? Vec3(light / float(samples)) : Vec3((light / float(seenTimes)).cwiseQuotient(now.albedo[i].cwiseMax(0.01f)));
                    now.depth[i] = depth;
                    now.soft[i] = soft;
                    now.blur[i] = blur / float(step);
                    now.count[i] = float(samples);
                    // El cielo no tiene grano: se queda como está, salvo si antes asomaba ahí algo desenfocado.
                    trust[i] = empty == samples && !(soft && sure > 0 && keptNormal[i].squaredNorm() > 1e-4f) ? -1.f : sure;
                    if (trust[i] < 0 && soft && sure > 0) {
                        const float had = std::min(keptCount[i], recipe.remember * float(recipe.samples));
                        now.light[i] = (now.light[i] * now.count[i] + kept[i] * had) / (now.count[i] + had);
                        now.count[i] += had;
                    }
                }
            }
        });
        check();
        double spent = 0, known = 0;
        for (const auto& [a, b] : work) spent += a, known += b;
        stats.samples = spent / (double(width) * double(height));
        stats.reused = known / double(now.light.size());
        cache->refresh(192);

        // ---- Promedio con lo anterior, salvo donde la luz ha cambiado
        if (number > 0) forgetUncovered(now, trust);
        const std::vector<float> change = number > 0 ? changes(now, kept, keptCount, trust) : std::vector<float>();
        const std::vector<float> busy = nearMotion(alive, w, h);
        tbb::parallel_for(tbb::blocked_range<size_t>(0, now.light.size(), 4096), [&](const tbb::blocked_range<size_t>& range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                if (!(trust[i] > 0)) continue;
                const float most = std::lerp(recipe.remember, recipe.follow, busy[i]) * float(recipe.samples);
                const float changed = change[i], had = std::min(keptCount[i], most) * (1 - changed) * std::min(trust[i] * 1.5f, 1.f), total = had + now.count[i];
                now.light[i] = (now.light[i] * now.count[i] + kept[i] * had) / total;
                if (now.soft[i]) {
                    now.albedo[i] = (now.albedo[i] * now.count[i] + keptAlbedo[i] * had) / total;
                    now.normal[i] = (now.normal[i] * now.count[i] + keptNormal[i] * had) / total;
                }
                now.count[i] = total;
                trust[i] *= 1 - changed;
            }
        });
        stats.trace = lap();

        // ---- Limpieza
        RenderLayers layers{w, h, now.light, now.albedo, now.normal};
        tbb::parallel_for(tbb::blocked_range<size_t>(0, now.light.size(), 4096), [&](const tbb::blocked_range<size_t>& range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                layers.color[i] = now.light[i].cwiseProduct(now.albedo[i]);
            }
        });
        std::vector<Vec3> fine;
        try {
            fine = cleanRender(layers, stop);
        } catch (const std::runtime_error&) {
            check();
            fine = layers.color;  // sin el archivo de la IA queda algo de grano
        }
        check();
        // Lo que aún tiembla tras la limpieza se junta con lo que se vio antes, sin dejar rastro de lo que ya no está.
        std::vector<Vec3> light(fine.size());
        tbb::parallel_for(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = now.index(x, y);
                if (trust[i] < 0) {
                    light[i] = now.light[i];
                    continue;
                }
                light[i] = fine[i].cwiseQuotient(now.albedo[i].cwiseMax(0.01f));
                if (!(trust[i] > 0)) continue;
                Vec3 low = light[i], high = light[i];
                for (int v = std::max(y - 1, 0); v <= std::min(y + 1, h - 1); ++v)
                    for (int u = std::max(x - 1, 0); u <= std::min(x + 1, w - 1); ++u) {
                        const size_t k = now.index(u, v);
                        if (trust[k] < 0) continue;
                        const Vec3 c = fine[k].cwiseQuotient(now.albedo[k].cwiseMax(0.01f));
                        low = low.cwiseMin(c);
                        high = high.cwiseMax(c);
                    }
                const Vec3 past = clean[i].cwiseMax(low * 0.95f).cwiseMin(high * 1.05f);
                // Al moverse, mezclar tantas veces emborronaría: ahí la vista tampoco nota el temblor.
                light[i] = mix(light[i], past, std::lerp(0.8f, 0.6f, busy[i]) * std::min(trust[i], 1.f) * std::exp(-flow[i].norm() / float(step)));
            }
        });
        stats.clean = lap();

        // ---- Imagen final
        std::vector<Vec3> color(size_t(width) * size_t(height));
        std::vector<float> depth(color.size());
        if (step == 1) {
            for (size_t i = 0; i < color.size(); ++i) color[i] = light[i].cwiseProduct(now.albedo[i].cwiseMax(0.01f));
            depth = now.depth;
            motion = flow;
        } else enlarge(t, rule, now, light, flow, color, depth, motion);
        check();
        if (number > 0 && options.shutter > 0) blurMotion(color, depth, motion);
        for (Vec3& c : color) c *= t.brightness;
        glow(color, width, height, options.glow);
        Image out{width, height, std::vector<uint8_t>(color.size() * 4, 255)};
        const float fade = std::clamp(t.scene.fade, 0.f, 1.f);
        tbb::parallel_for(0, height, [&](int y) {
            for (int x = 0; x < width; ++x) {
                const size_t i = size_t(y) * size_t(width) + size_t(x);
                const Vec3 c = onScreen(filmTone(color[i] * cornerFall(x, y, width, height, options.vignette)) * fade) * 255;
                // Un poco de tramado para que los degradados suaves no salgan a franjas.
                const float dither = Dice(i, 11)() - 0.5f;
                for (int k = 0; k < 3; ++k) out.rgba[4 * i + size_t(k)] = uint8_t(std::clamp(int(std::lround(c[k] + dither * 0.9f)), 0, 255));
            }
        });
        forgetOutlines(now, flow);
        past = std::move(now);
        shown = std::move(light);
        old = view;
        before = std::move(made);
        ++number;
        stats.finish = lap();
        return out;
    }

    /// Cuánto le toca a cada lugar lo que se mueve: 1 encima y 0 a partir de un octavo de la altura.
    static std::vector<float> nearMotion(const std::vector<uint8_t>& alive, int w, int h) {
        constexpr int kSide = 4;
        const int across = (w + kSide - 1) / kSide, down = (h + kSide - 1) / kSide;
        std::vector<float> zone(size_t(across) * size_t(down), 0);
        const auto at = [&](int x, int y) -> float& { return zone[size_t(y) * size_t(across) + size_t(x)]; };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (alive[size_t(y) * size_t(w) + size_t(x)]) at(x / kSide, y / kSide) = 1;
        const float less = 8.f * kSide / float(h);
        for (int y = 0; y < down; ++y) {
            for (int x = 1; x < across; ++x) at(x, y) = std::max(at(x, y), at(x - 1, y) - less);
            for (int x = across - 2; x >= 0; --x) at(x, y) = std::max(at(x, y), at(x + 1, y) - less);
        }
        for (int y = 1; y < down; ++y)
            for (int x = 0; x < across; ++x) at(x, y) = std::max(at(x, y), at(x, y - 1) - less);
        for (int y = down - 2; y >= 0; --y)
            for (int x = 0; x < across; ++x) at(x, y) = std::max(at(x, y), at(x, y + 1) - less);
        std::vector<float> out(alive.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) out[size_t(y) * size_t(w) + size_t(x)] = std::min(1.f, 1.5f * at(x / kSide, y / kSide));
        return out;
    }

    /// En el contorno de lo que se mueve, un píxel mezcla la luz de lo que se va y de lo
    /// que queda. Si se aprovechara después, dejaría un rastro.
    void forgetOutlines(Layers& now, const std::vector<Vec2>& flow) const {
        std::vector<uint8_t> forget(now.count.size(), 0);
        tbb::parallel_for(0, now.height, [&](int y) {
            for (int x = 0; x < now.width; ++x) {
                const size_t i = now.index(x, y);
                for (int v = std::max(y - 1, 0); v <= std::min(y + 1, now.height - 1); ++v)
                    for (int u = std::max(x - 1, 0); u <= std::min(x + 1, now.width - 1); ++u) forget[i] |= (flow[now.index(u, v)] - flow[i]).squaredNorm() > 0.1f;
            }
        });
        for (size_t i = 0; i < forget.size(); ++i)
            if (forget[i]) now.count[i] = 0;
    }

    /// Lo que acaba de quedar a la vista tenía delante otra cosa, y su color llegaba, borroso,
    /// a los píxeles de alrededor: lo que se recuerda de ellos tampoco vale.
    void forgetUncovered(const Layers& now, std::vector<float>& trust) const {
        const int w = now.width, h = now.height;
        const size_t across = size_t(w) + 1;
        std::vector<int> marks(across * (size_t(h) + 1), 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = now.index(x, y);
                if (trust[i] != 0) continue;
                const int r = 1 + int(std::ceil(std::min(std::max(now.blur[i], past.blur[i]), 0.1f * float(h))));
                const size_t x0 = size_t(std::max(x - r, 0)), x1 = size_t(std::min(x + r + 1, w)), y0 = size_t(std::max(y - r, 0)), y1 = size_t(std::min(y + r + 1, h));
                ++marks[y0 * across + x0], --marks[y0 * across + x1], --marks[y1 * across + x0], ++marks[y1 * across + x1];
            }
        for (size_t y = 0; y <= size_t(h); ++y)
            for (size_t x = 1; x < across; ++x) marks[y * across + x] += marks[y * across + x - 1];
        for (size_t k = across; k < marks.size(); ++k) marks[k] += marks[k - across];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (float& sure = trust[now.index(x, y)]; sure > 0 && marks[size_t(y) * across + size_t(x)] > 0) sure = 0;
    }

    static float part(float v) { return v - std::floor(v); }
    /// Qué se ve de lo que está a medio recortar: siempre lo mismo en cada píxel.
    static float cutOf(size_t pixel, int s) { return part(0.6180339887f * float(s) + Dice(pixel, 7)()); }
    /// Lugar de la muestra `s` dentro del píxel. La primera, en el centro. En los cuadros
    /// grandes, cerca de él: los bordes se ponen después.
    float offset(int s, float ratio) const {
        const float v = part(0.5f + ratio * float(s));
        return recipe.step > 1 ? 0.25f + v / 2 : v;
    }

    static Vec3 pastTriangle(const LightTracer& t, const FirstSeen& s, const std::vector<Vec3>& places) {
        const Triangle& tri = t.tris[size_t(s.triangle)];
        return places[size_t(tri[0])] * (1 - s.u - s.v) + places[size_t(tri[1])] * s.u + places[size_t(tri[2])] * s.v;
    }

    /// Antes del primer fotograma de un plano se mira la escena por encima, para que ya haya luz recordada.
    void warm(const LightTracer& t, const TraceOptions& rule, const std::stop_token& stop) const {
        for (int pass = 0; pass < 6; ++pass) {
            tbb::parallel_for(0, (options.height + 7) / 8, [&](int y) {
                if (stop.stop_requested()) return;
                for (int x = 0; x < (options.width + 7) / 8; ++x) {
                    Dice dice(uint64_t(y) * 65536 + uint64_t(x), 1000 + uint64_t(pass));
                    PixelSample seen;
                    const float px = (float(x) + dice()) * 8, py = (float(y) + dice()) * 8;
                    t.trace(t.straightRay(px, py), dice, seen, rule);
                }
            });
            cache->refresh(192);
        }
    }

    /// Cuánto ha cambiado la luz de cada lugar, de 0 a 1. Se comparan medias de zonas:
    /// en un solo píxel, el grano parecería un cambio.
    std::vector<float> changes(const Layers& now, const std::vector<Vec3>& kept, const std::vector<float>& keptCount, const std::vector<float>& trust) const {
        constexpr int kSide = 7;
        const int w = now.width, h = now.height, across = (w + kSide - 1) / kSide, down = (h + kSide - 1) / kSide;
        std::vector<float> zone(size_t(across) * size_t(down), 0);
        tbb::parallel_for(0, down, [&](int zy) {
            for (int zx = 0; zx < across; ++zx) {
                double sum = 0, squares = 0, level = 0;
                int n = 0;
                for (int y = zy * kSide; y < std::min(h, (zy + 1) * kSide); ++y)
                    for (int x = zx * kSide; x < std::min(w, (zx + 1) * kSide); ++x) {
                        const size_t i = now.index(x, y);
                        if (!(trust[i] > 0) || keptCount[i] < 4) continue;
                        const double a = luminance(now.light[i]), b = luminance(kept[i]), d = a - b;
                        sum += d, squares += d * d, level += b;
                        ++n;
                    }
                if (n < 12) continue;
                const double mean = sum / n, noise = std::sqrt(std::max(squares / n - mean * mean, 1e-12) / n), relative = std::abs(mean) / (level / n + std::abs(mean) + 1e-6);
                zone[size_t(zy) * size_t(across) + size_t(zx)] = smooth(float(std::abs(mean) / noise), 3.f, 6.f) * smooth(float(relative), 0.03f, 0.15f);
            }
        });
        std::vector<float> out(now.light.size(), 0);
        tbb::parallel_for(0, h, [&](int y) {
            const float v = (float(y) + 0.5f) / kSide - 0.5f;
            const int y0 = int(std::floor(v));
            const float b = v - float(y0);
            const auto at = [&](int i, int j) { return zone[size_t(std::clamp(j, 0, down - 1)) * size_t(across) + size_t(std::clamp(i, 0, across - 1))]; };
            for (int x = 0; x < w; ++x) {
                const float u = (float(x) + 0.5f) / kSide - 0.5f;
                const int x0 = int(std::floor(u));
                const float a = u - float(x0);
                out[now.index(x, y)] = (at(x0, y0) * (1 - a) + at(x0 + 1, y0) * a) * (1 - b) + (at(x0, y0 + 1) * (1 - a) + at(x0 + 1, y0 + 1) * a) * b;
            }
        });
        return out;
    }

    /// Da a cada píxel la luz de los cuadros vecinos que tienen su misma forma, y su propio color.
    void enlarge(const LightTracer& t, const TraceOptions& rule, const Layers& small, const std::vector<Vec3>& light, const std::vector<Vec2>& flow,
                 std::vector<Vec3>& color, std::vector<float>& depth, std::vector<Vec2>& motion) const {
        const int step = recipe.step;
        tbb::parallel_for(tbb::blocked_range<int>(0, options.height, 4), [&](const tbb::blocked_range<int>& rows) {
            for (int y = rows.begin(); y < rows.end(); ++y)
                for (int x = 0; x < options.width; ++x) {
                    const size_t i = size_t(y) * size_t(options.width) + size_t(x);
                    Vec3 sum = Vec3::Zero();
                    float nearest = kInfinite;
                    const float u = (float(x) + 0.5f) / float(step) - 0.5f, v = (float(y) + 0.5f) / float(step) - 0.5f;
                    const int x0 = int(std::floor(u)), y0 = int(std::floor(v));
                    const float a = u - float(x0), b = v - float(y0);
                    for (int s = 0; s < recipe.edges; ++s) {
                        Dice dice(i, 0x700 + uint64_t(s));
                        TraceOptions look = rule;
                        look.only = true;
                        look.cut = part(0.6180339887f * float(s) + dice());
                        PixelSample seen;
                        const Vec3 own = t.trace(t.straightRay(float(x) + part(0.7548776662f * float(s + 1)), float(y) + part(0.5698402910f * float(s + 1))), dice, seen, look);
                        const float away = seen.depth > 0 ? seen.depth : kInfinite;
                        nearest = std::min(nearest, away);
                        if (std::isinf(away)) {
                            sum += own;
                            continue;
                        }
                        Vec3 mean = Vec3::Zero(), loose = Vec3::Zero();
                        float total = 0, any = 0;
                        for (int j = -1; j <= 2; ++j)
                            for (int k = -1; k <= 2; ++k) {
                                const int p = x0 + k, q = y0 + j;
                                if (p < 0 || q < 0 || p >= small.width || q >= small.height) continue;
                                const size_t m = small.index(p, q);
                                if (std::isinf(small.depth[m])) continue;
                                const float dx = float(k) - a, dy = float(j) - b, close = std::exp(-(dx * dx + dy * dy) * 1.1f);
                                const float gap = std::abs(small.depth[m] - away) / (0.02f * away);
                                const float turn = std::max(small.normal[m].dot(seen.normal), 0.f);
                                const float same = close * std::exp(-gap) * std::pow(turn, 12.f);
                                mean += light[m] * same, total += same;
                                loose += light[m] * close / (1 + gap), any += close / (1 + gap);
                            }
                        // Una hoja finísima puede no aparecer en ningún cuadro: vale lo de alrededor.
                        const Vec3 l = total > 1e-3f ? Vec3(mean / total) : any > 0 ? Vec3(loose / any) : Vec3(Vec3::Zero());
                        sum += l.cwiseProduct(seen.albedo);
                    }
                    color[i] = sum / float(recipe.edges);
                    depth[i] = nearest;
                    motion[i] = flow[small.index(std::min(x / step, small.width - 1), std::min(y / step, small.height - 1))];
                }
        });
    }

    /// Estela de lo que se mueve mientras el obturador está abierto (McGuire y otros, 2012).
    void blurMotion(std::vector<Vec3>& color, const std::vector<float>& depth, const std::vector<Vec2>& motion) const {
        constexpr int kTile = 16, kTaps = 13;
        const int w = options.width, h = options.height, across = (w + kTile - 1) / kTile, down = (h + kTile - 1) / kTile;
        const float half = std::min(options.shutter, 1.f) / 2;
        const auto longest = [](const Vec2& a, const Vec2& b) { return a.squaredNorm() >= b.squaredNorm() ? a : b; };
        std::vector<Vec2> tiles(size_t(across) * size_t(down), Vec2::Zero()), wide = tiles;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                Vec2& tile = tiles[size_t(y / kTile) * size_t(across) + size_t(x / kTile)];
                tile = longest(tile, motion[size_t(y) * size_t(w) + size_t(x)]);
            }
        for (int y = 0; y < down; ++y)
            for (int x = 0; x < across; ++x)
                for (int v = std::max(y - 1, 0); v <= std::min(y + 1, down - 1); ++v)
                    for (int u = std::max(x - 1, 0); u <= std::min(x + 1, across - 1); ++u) {
                        Vec2& out = wide[size_t(y) * size_t(across) + size_t(x)];
                        out = longest(out, tiles[size_t(v) * size_t(across) + size_t(u)]);
                    }
        const std::vector<Vec3> sharp = color;
        tbb::parallel_for(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                Vec2 along = wide[size_t(y / kTile) * size_t(across) + size_t(x / kTile)] * half;
                float reach = along.norm();
                if (reach < 0.5f) continue;
                if (reach > 1.5f * kTile) along *= 1.5f * kTile / reach, reach = 1.5f * kTile;
                const float own = std::max(motion[i].norm() * half, 0.5f), jitter = Dice(i, 21)() - 0.5f;
                Vec3 sum = sharp[i] / own;
                float total = 1 / own;
                for (int s = 0; s < kTaps; ++s) {
                    const float at = (float(s) + 0.5f + jitter * 0.9f) / kTaps * 2 - 1;
                    const int u = int(std::floor(float(x) + 0.5f + along.x() * at)), v = int(std::floor(float(y) + 0.5f + along.y() * at));
                    if (u < 0 || v < 0 || u >= w || v >= h) continue;
                    const size_t k = size_t(v) * size_t(w) + size_t(u);
                    const float distance = std::abs(at) * reach, theirs = std::max(motion[k].norm() * half, 0.5f);
                    const float front = std::isinf(depth[k]) ? 0.f : std::clamp(1 - (depth[k] - depth[i]) / (0.02f * depth[k]), 0.f, 1.f);
                    const float behind = std::isinf(depth[i]) ? 0.f : std::clamp(1 - (depth[i] - depth[k]) / (0.02f * depth[i]), 0.f, 1.f);
                    const auto cone = [&](float r) { return std::clamp(1 - distance / r, 0.f, 1.f); };
                    const auto disc = [&](float r) { return 1 - smooth(distance, 0.95f * r, 1.05f * r); };
                    const float weight = front * cone(theirs) + (std::isinf(depth[k]) ? 1.f : behind) * cone(own) + disc(theirs) * disc(own) * 2;
                    sum += sharp[k] * weight;
                    total += weight;
                }
                color[i] = sum / total;
            }
        });
    }
};

FilmRenderer::FilmRenderer(const FilmOptions& options) : impl_(std::make_unique<Impl>(options)) {}
FilmRenderer::~FilmRenderer() = default;
Image FilmRenderer::frame(std::shared_ptr<const Geometry> geometry, const OrbitCamera& view, std::stop_token stop) {
    if (!geometry) throw std::runtime_error("No hay nada que dibujar");
    return impl_->frame(geometry, view, stop);
}
void FilmRenderer::cut() { impl_->cut(); }
int FilmRenderer::warmup(FilmQuality) { return 6; }
const FilmRenderer::Stats& FilmRenderer::stats() const { return impl_->stats; }

}  // namespace ff
