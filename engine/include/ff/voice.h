#pragma once

#include <functional>
#include <stop_token>
#include <string>

namespace ff {

/// Segundos que dura una frase dicha con esa voz: exactos si está instalada y, si no, estimados.
double speechSeconds(const std::string& text, const std::string& voice, double speed);
bool voiceInstalled();
void installVoice(const std::function<void(double)>& progress = {}, std::stop_token stop = {});

}  // namespace ff
