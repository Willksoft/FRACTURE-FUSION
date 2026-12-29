#include "panorama.h"

#include "sky_photo.h"

#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <tuple>

namespace ff {
namespace {

Vec3 directionAt(int x, int y, int width, int height) {
    const float turn = ((float(x) + 0.5f) / float(width) - 0.5f) * 2 * kPi, down = (float(y) + 0.5f) / float(height) * kPi;
    return {std::sin(turn) * std::sin(down), std::cos(down), -std::cos(turn) * std::sin(down)};
}

/// Funciones suaves sobre la esfera: con nueve basta para la luz difusa (Ramamoorthi y Hanrahan, 2001).
std::array<float, 9> waves(const Vec3& d) {
    return {0.282095f, 0.488603f * d.y(), 0.488603f * d.z(), 0.488603f * d.x(), 1.092548f * d.x() * d.y(), 1.092548f * d.y() * d.z(),
            0.315392f * (3 * d.z() * d.z() - 1), 1.092548f * d.x() * d.z(), 0.546274f * (d.x() * d.x() - d.y() * d.y())};
}

template <class F>
std::shared_ptr<const Texture> paint(int width, int height, const F& at) {
    Image im{width, height, std::vector<uint8_t>(size_t(width) * size_t(height) * 4, 255)};
    tbb::parallel_for(0, height, [&](int y) {
        for (int x = 0; x < width; ++x) {
            const Vec3 c = at(directionAt(x, y, width, height));
            for (int k = 0; k < 3; ++k) im.rgba[4 * (size_t(y) * size_t(width) + size_t(x)) + size_t(k)] = uint8_t(std::lround(std::clamp(c[k], 0.f, 1.f) * 255));
        }
    });
    return std::make_shared<const Texture>(std::move(im));
}

}  // namespace

std::vector<std::shared_ptr<const Texture>> panoramaOf(const SceneSettings& scene) {
    if (scene.environment <= 0) return {};
    static std::mutex busy;
    static std::tuple<int32_t, float, float> last{0, 0.f, 0.f};
    static std::vector<std::shared_ptr<const Texture>> kept;
    const std::lock_guard lock(busy);
    const std::tuple<int32_t, float, float> key{scene.environment, scene.environmentTurn, scene.sky};
    if (key == last) return kept;
    const auto image = textures::get(scene.environment);
    if (!image) return {};
    const SkyPhoto photo(image, scene.environmentTurn, scene.sky);
    std::array<Vec3, 9> amount;
    amount.fill(Vec3::Zero());
    constexpr int kWidth = 128, kHeight = 64;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const Vec3 d = directionAt(x, y, kWidth, kHeight);
            const Vec3 light = photo.light(d) * (std::sqrt(std::max(0.f, 1 - d.y() * d.y())) * 2 * kPi * kPi / float(kWidth * kHeight));
            const auto w = waves(d);
            for (size_t i = 0; i < 9; ++i) amount[i] += light * w[i];
        }
    // Lo que queda de cada función al sumar la luz de medio mundo, ya dividido entre pi.
    constexpr float kLeft[9] = {1, 2.f / 3, 2.f / 3, 2.f / 3, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f};
    kept = {paint(1024, 512, [&](const Vec3& d) {
                const Vec3 c = photo.sharp(d);
                return toDisplay(c.cwiseQuotient(Vec3::Ones() + c * 0.35f));
            }),
            paint(64, 32, [&](const Vec3& d) {
                const auto w = waves(d);
                Vec3 sum = Vec3::Zero();
                for (size_t i = 0; i < 9; ++i) sum += amount[i] * (w[i] * kLeft[i]);
                return Vec3((sum.cwiseMax(0.f) / 8).cwiseSqrt());  // el shader lo deshace
            })};
    last = key;
    return kept;
}

}  // namespace ff
