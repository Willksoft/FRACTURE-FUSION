#include "ff/voice.h"
#include "nodes/nodes.h"

#include <algorithm>
#include <stdexcept>

// Provisional: lo sustituye el taller de sonido.
namespace ff {

double speechSeconds(const std::string& text, const std::string&, double speed) { return std::max(0.4, double(text.size()) * 0.065) / speed; }
bool voiceInstalled() { return false; }
void installVoice(const std::function<void(double)>&, std::stop_token) { throw std::runtime_error("Las voces aún no están en esta versión"); }

namespace nodes {

void registerVoice(Registry& r) {
    r.add({.id = "voice", .label = "Voz", .category = category::cinema, .description = "Provisional.", .inputs = {{"Voz anterior", true}},
           .params = {ParamSpec::text("text", "Texto", ""), ParamSpec::choice("voice", "Voz", {{"ef_dora", "Dora, española"}, {"em_alex", "Alex, español"}}), ParamSpec::text("who", "Quién", ""),
                      ParamSpec::real("start", "Empieza", 0, 0, 100), ParamSpec::real("speed", "Velocidad", 1, 0.5, 2), ParamSpec::real("pitch", "Tono", 0, -12, 12)},
           .cook = [](CookContext& c) { return c.hasInput(0) ? c.input(0) : Geometry{}; }});
}

}  // namespace nodes
}  // namespace ff
