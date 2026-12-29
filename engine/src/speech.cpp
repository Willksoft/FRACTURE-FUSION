#include "ff/speech.h"

#include <algorithm>

namespace ff {
namespace {
constexpr const char* kNames[Mouth::Count] = {"mouth_open", "mouth_wide", "mouth_round", "mouth_pucker", "mouth_closed", "mouth_teeth_lip", "mouth_tongue"};
}

void Mouth::store(Geometry& g) const {
    g.detail.resize(1);
    for (size_t i = 0; i < Count; ++i) g.detail.edit<float>(kNames[i])[0] = amount[i];
    g.detail.edit<float>("mouth_loud")[0] = loud;
    g.detail.edit<int32_t>("mouth_talking")[0] = talking;
}

Mouth Mouth::of(const Geometry& g) {
    Mouth m;
    const auto read = [&](const char* name, float& value) {
        if (const auto* column = g.detail.find<float>(name); column && !column->empty() && (*column)[0] > 0) value = std::min((*column)[0], 1.f);
    };
    for (size_t i = 0; i < Count; ++i) read(kNames[i], m.amount[i]);
    read("mouth_loud", m.loud);
    if (const auto* column = g.detail.find<int32_t>("mouth_talking"); column && !column->empty()) m.talking = (*column)[0] != 0;
    return m;
}

}  // namespace ff
