#include "ff/roto.h"

#include "ff/node_type.h"
#include "parallel.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace ff {
namespace {

constexpr size_t kMostPoints = 10'000;

/// Siguiente palabra de una línea.
std::string_view word(std::string_view& line) {
    const size_t start = std::min(line.find_first_not_of(" \t\r,;"), line.size());
    line.remove_prefix(start);
    const size_t end = std::min(line.find_first_of(" \t\r,;"), line.size());
    const std::string_view out = line.substr(0, end);
    line.remove_prefix(end);
    return out;
}

template <class T>
bool number(std::string_view text, T& out) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    return error == std::errc() && end == text.data() + text.size();
}

}  // namespace

Roto Roto::parse(std::string_view text) {
    Roto out;
    int number_ = 0;
    while (!text.empty()) {
        ++number_;
        const size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const auto wrong = [&] {
            throw CookError("No se entiende la línea " + std::to_string(number_) + " del contorno. Cada punto es «x y», y cada fotograma, «@12»");
        };
        const std::string_view first = word(line);
        if (first.empty() || first.front() == '#') continue;
        if (first.front() == '@') {
            int frame = 0;
            if (!number(first.substr(1), frame) || !word(line).empty()) wrong();
            out.keys_.push_back({frame, {}});
            continue;
        }
        Vec2 p;
        if (!number(first, p.x()) || !number(word(line), p.y()) || !word(line).empty() || !p.allFinite() || p.cwiseAbs().maxCoeff() > 1000) wrong();
        if (out.keys_.empty()) out.keys_.push_back({1, {}});
        out.keys_.back().points.push_back(p);
        if (out.keys_.back().points.size() > kMostPoints) throw CookError("El contorno tiene demasiados puntos");
    }
    if (out.keys_.empty()) throw CookError("El contorno está vacío");
    std::stable_sort(out.keys_.begin(), out.keys_.end(), [](const Key& a, const Key& b) { return a.frame < b.frame; });
    for (size_t i = 0; i < out.keys_.size(); ++i) {
        if (out.keys_[i].points.size() < 3) throw CookError("Un contorno necesita al menos tres puntos");
        if (out.keys_[i].points.size() != out.keys_[0].points.size()) throw CookError("El contorno debe tener los mismos puntos en todos los fotogramas");
        if (i > 0 && out.keys_[i].frame == out.keys_[i - 1].frame)
            throw CookError("El fotograma " + std::to_string(out.keys_[i].frame) + " está dos veces en el contorno");
    }
    return out;
}

std::string Roto::text() const {
    std::string out;
    const auto append = [&](float v) {
        char buffer[32];
        const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, std::round(v * 1e5f) / 1e5f);
        out.append(buffer, end);
    };
    for (const Key& k : keys_) {
        if (keys_.size() > 1 || k.frame != 1) out += '@' + std::to_string(k.frame) + '\n';
        for (const Vec2& p : k.points) {
            append(p.x());
            out += ' ';
            append(p.y());
            out += '\n';
        }
    }
    return out;
}

std::vector<Vec2> Roto::at(int frame) const {
    const auto after = std::find_if(keys_.begin(), keys_.end(), [&](const Key& k) { return k.frame > frame; });
    if (after == keys_.begin()) return after->points;
    const Key& a = *std::prev(after);
    if (after == keys_.end()) return a.points;
    const float t = float(frame - a.frame) / float(after->frame - a.frame);
    std::vector<Vec2> out = a.points;
    for (size_t i = 0; i < out.size(); ++i) out[i] += (after->points[i] - out[i]) * t;
    return out;
}

void Roto::set(int frame, bool animated, std::vector<Vec2> points) {
    if (!animated) {
        keys_.front().points = std::move(points);
        return;
    }
    const auto it = std::find_if(keys_.begin(), keys_.end(), [&](const Key& k) { return k.frame >= frame; });
    if (it != keys_.end() && it->frame == frame) it->points = std::move(points);
    else keys_.insert(it, {frame, std::move(points)});
}

size_t Roto::insert(int frame, bool animated, const Vec2& point) {
    std::vector<Vec2> now = animated ? at(frame) : keys_.front().points;
    size_t side = 0;
    float best = std::numeric_limits<float>::infinity(), along = 0;
    for (size_t i = 0; i < now.size(); ++i) {
        const Vec2 a = now[i], d = now[(i + 1) % now.size()] - a;
        const float t = d.squaredNorm() > 0 ? std::clamp((point - a).dot(d) / d.squaredNorm(), 0.f, 1.f) : 0.f;
        const float distance = (point - a - d * t).norm();
        if (distance < best) best = distance, side = i, along = t;
    }
    const auto place = std::ptrdiff_t(side + 1);
    for (Key& k : keys_) {
        const Vec2 a = k.points[side], b = k.points[(side + 1) % k.points.size()];
        k.points.insert(k.points.begin() + place, Vec2(a + (b - a) * along));
    }
    now.insert(now.begin() + place, point);
    set(frame, animated, std::move(now));
    return side + 1;
}

bool Roto::remove(size_t index) {
    if (keys_[0].points.size() <= 3 || index >= keys_[0].points.size()) return false;
    for (Key& k : keys_) k.points.erase(k.points.begin() + std::ptrdiff_t(index));
    return true;
}

std::vector<Vec2> rotoOutline(const std::vector<Vec2>& points, bool smooth) {
    if (!smooth || points.size() < 3) return points;
    std::vector<Vec2> out;
    constexpr int kSteps = 16;
    const size_t n = points.size();
    for (size_t i = 0; i < n; ++i) {
        const Vec2 &a = points[(i + n - 1) % n], &b = points[i], &c = points[(i + 1) % n], &d = points[(i + 2) % n];
        for (int s = 0; s < kSteps; ++s) {
            const float t = float(s) / kSteps, t2 = t * t, t3 = t2 * t;
            out.push_back(0.5f * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (3 * b - a - 3 * c + d) * t3));
        }
    }
    return out;
}

std::vector<float> rotoFill(const std::vector<Vec2>& outline, int width, int height) {
    std::vector<float> out(size_t(width) * size_t(height), 0.f);
    std::vector<Vec2d> p;
    for (const Vec2& q : outline) p.emplace_back((0.5 + double(q.x())) * width, (0.5 - double(q.y())) * height);
    constexpr int kLines = 5;  // por píxel de alto; a lo ancho, la parte cubierta es exacta
    parallelFor(size_t(height), 8, [&](size_t y) {
        float* row = &out[y * size_t(width)];
        std::vector<std::pair<double, int>> cuts;
        for (int s = 0; s < kLines; ++s) {
            const double at = double(y) + (s + 0.5) / kLines;
            cuts.clear();
            for (size_t i = 0; i < p.size(); ++i) {
                const Vec2d &a = p[i], &b = p[(i + 1) % p.size()];
                if ((a.y() <= at) == (b.y() <= at)) continue;
                cuts.emplace_back(a.x() + (b.x() - a.x()) * (at - a.y()) / (b.y() - a.y()), a.y() < b.y() ? 1 : -1);
            }
            std::sort(cuts.begin(), cuts.end());
            int inside = 0;
            for (size_t i = 0; i + 1 < cuts.size(); ++i) {
                inside += cuts[i].second;
                if (inside == 0) continue;
                const double from = std::clamp(cuts[i].first, 0., double(width)), to = std::clamp(cuts[i + 1].first, 0., double(width));
                for (int x = int(from); x < width && double(x) < to; ++x)
                    row[x] += float((std::min(to, x + 1.) - std::max(from, double(x))) / kLines);
            }
        }
    });
    return out;
}

}  // namespace ff
