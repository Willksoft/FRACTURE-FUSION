#include "sky_photo.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>

namespace ff {
namespace {

constexpr float kPiF = float(kPi);

/// Ángulo de una dirección, más deprisa que std::atan2 y con un error menor que una milésima de grado.
float angleOf(float y, float x) {
    const float ax = std::abs(x), ay = std::abs(y), most = std::max(ax, ay);
    if (!(most > 0)) return 0;
    const float q = std::min(ax, ay) / most, s = q * q;
    float a = ((((((0.0028662257f * s - 0.0161657367f) * s + 0.0429096138f) * s - 0.0752896400f) * s + 0.1065626393f) * s - 0.1420889944f) * s + 0.1999355085f) * s - 0.3333314528f;
    a = a * s * q + q;
    if (ay > ax) a = kPiF / 2 - a;
    if (x < 0) a = kPiF - a;
    return y < 0 ? -a : a;
}

float bright(const Vec3& c) { return c.dot(Vec3(0.2126f, 0.7152f, 0.0722f)); }

}  // namespace

SkyPhoto::SkyPhoto(std::shared_ptr<const Texture> photo, float turn, float strength) : image_(std::move(photo)), turn_(turn / 360) {
    const Texture& image = *image_;
    // Se ilumina con una copia reducida: buscar en ella es más rápido y hace menos grano.
    width_ = std::clamp(image.width(), 1, 1024);
    height_ = std::clamp(image.height(), 1, 512);
    map_.assign(size_t(width_) * size_t(height_), Vec3::Zero());
    tbb::parallel_for(0, height_, [&](int y) {
        const int y0 = int(int64_t(y) * image.height() / height_), y1 = std::max(int(int64_t(y + 1) * image.height() / height_), y0 + 1);
        for (int x = 0; x < width_; ++x) {
            const int x0 = int(int64_t(x) * image.width() / width_), x1 = std::max(int(int64_t(x + 1) * image.width() / width_), x0 + 1);
            Vec3 sum = Vec3::Zero();
            for (int v = y0; v < y1; ++v)
                for (int u = x0; u < x1; ++u) sum += image.light(u, v);
            map_[size_t(y) * size_t(width_) + size_t(x)] = sum / float((y1 - y0) * (x1 - x0));
        }
    });

    std::vector<double> weight(map_.size());
    std::vector<float> area(size_t(height_), 0);
    double total = 0;
    Eigen::Vector3d ground = Eigen::Vector3d::Zero(), whole = ground;
    for (int y = 0; y < height_; ++y) {
        const double top = std::cos(kPi * y / height_), bottom = std::cos(kPi * (y + 1) / height_), cell = (top - bottom) * 2 * kPi / width_;
        area[size_t(y)] = float(cell);
        for (int x = 0; x < width_; ++x) {
            const size_t i = size_t(y) * size_t(width_) + size_t(x);
            whole += map_[i].cast<double>() * cell;
            const double up = (std::max(top, 0.0) + std::max(bottom, 0.0)) / 2;
            ground += map_[i].cast<double>() * (cell * up);
            total += weight[i] = double(bright(map_[i])) * cell;
        }
    }
    const double mean = total / (4 * kPi);
    scale_ = mean > 1e-9 ? strength / float(mean) : 0;
    ground_ = (ground / kPi).cast<float>() * scale_;
    average_ = (whole / (4 * kPi)).cast<float>() * scale_;
    for (Vec3& c : map_) c *= scale_;

    const size_t n = map_.size();
    density_.assign(n, 0);
    slots_.resize(n);
    std::vector<int32_t> poor, rich;
    for (size_t i = 0; i < n; ++i) {
        // Un poco de todo: así ninguna dirección con luz queda sin elegir.
        const double p = total > 0 ? 0.95 * weight[i] / total + 0.05 * double(area[i / size_t(width_)]) / (4 * kPi) : double(area[i / size_t(width_)]) / (4 * kPi);
        density_[i] = float(p) / area[i / size_t(width_)];
        weight[i] = p * double(n);
        (weight[i] < 1 ? poor : rich).push_back(int32_t(i));
    }
    while (!poor.empty() && !rich.empty()) {
        const int32_t a = poor.back(), b = rich.back();
        poor.pop_back();
        slots_[size_t(a)] = {float(weight[size_t(a)]), b};
        weight[size_t(b)] -= 1 - weight[size_t(a)];
        if (weight[size_t(b)] < 1) {
            rich.pop_back();
            poor.push_back(b);
        }
    }
    for (const auto* rest : {&poor, &rich})
        for (int32_t i : *rest) slots_[size_t(i)] = {1, i};
}

size_t SkyPhoto::cellOf(const Vec3& d) const {
    float u = 0.5f + angleOf(d.x(), -d.z()) / (2 * kPiF) + turn_;
    u -= std::floor(u);
    const float v = angleOf(std::sqrt(d.x() * d.x() + d.z() * d.z()), d.y()) / kPiF;
    const int x = std::clamp(int(u * float(width_)), 0, width_ - 1), y = std::clamp(int(v * float(height_)), 0, height_ - 1);
    return size_t(y) * size_t(width_) + size_t(x);
}

Vec3 SkyPhoto::sharp(const Vec3& d) const {
    const float u = 0.5f + angleOf(d.x(), -d.z()) / (2 * kPiF) + turn_, v = angleOf(std::sqrt(d.x() * d.x() + d.z() * d.z()), d.y()) / kPiF;
    const int w = image_->width(), h = image_->height();
    const float x = (u - std::floor(u)) * float(w) - 0.5f, y = v * float(h) - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float a = x - float(x0), b = y - float(y0);
    const auto read = [&](int i, int j) { return image_->light((i + w) % w, std::clamp(j, 0, h - 1)); };
    return ((read(x0, y0) * (1 - a) + read(x0 + 1, y0) * a) * (1 - b) + (read(x0, y0 + 1) * (1 - a) + read(x0 + 1, y0 + 1) * a) * b) * scale_;
}

Vec3 SkyPhoto::choose(float pick, float a, float b, Vec3& light, float& pdf) const {
    const float place = pick * float(slots_.size());
    size_t i = std::min(size_t(place), slots_.size() - 1);
    // Con medio millón de celdas, lo que sobra de `pick` tiene pocos decimales: el segundo sorteo sale de `a`.
    const Slot& slot = slots_[i];
    if (a < slot.keep) a /= std::max(slot.keep, 1e-9f);
    else {
        a = (a - slot.keep) / std::max(1 - slot.keep, 1e-9f);
        i = size_t(slot.other);
    }
    light = map_[i];
    pdf = density_[i];
    const int y = int(i / size_t(width_)), x = int(i % size_t(width_));
    const float top = std::cos(kPiF * float(y) / float(height_)), bottom = std::cos(kPiF * float(y + 1) / float(height_));
    const float up = top + (bottom - top) * std::clamp(b, 0.001f, 0.999f), side = std::sqrt(std::max(0.f, 1 - up * up));
    const float t = 2 * kPiF * ((float(x) + std::clamp(a, 0.001f, 0.999f)) / float(width_) - 0.5f - turn_);
    return {side * std::sin(t), up, -side * std::cos(t)};
}

}  // namespace ff
