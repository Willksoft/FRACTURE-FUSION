#include "ff/animation.h"

#include <algorithm>
#include <cmath>

namespace ff {

ParamValue valueAt(const std::vector<Keyframe>& keys, int frame) {
    const auto next = std::find_if(keys.begin(), keys.end(), [&](const Keyframe& k) { return k.frame >= frame; });
    if (next == keys.end()) return keys.back().value;
    if (next == keys.begin() || next->frame == frame) return next->value;
    const Keyframe &a = *std::prev(next), &b = *next;
    const double x = double(frame - a.frame) / (b.frame - a.frame), t = x * x * (3 - 2 * x);
    return std::visit(
        [&](const auto& from) -> ParamValue {
            using T = std::decay_t<decltype(from)>;
            const T& to = std::get<T>(b.value);
            if constexpr (std::is_same_v<T, double>) return from + (to - from) * t;
            else if constexpr (std::is_same_v<T, int>) return int(std::lround(from + (double(to) - from) * t));
            else if constexpr (std::is_same_v<T, Vec3>) return Vec3(from + (to - from) * float(t));
            else return from;
        },
        a.value);
}

ParamMap paramsAt(const Node& node, int frame) {
    ParamMap params = node.params;
    for (const auto& [name, keys] : node.keys)
        if (!keys.empty()) params.insert_or_assign(name, valueAt(keys, frame));
    return params;
}

}  // namespace ff
