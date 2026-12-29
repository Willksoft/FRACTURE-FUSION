#include "ff/sound.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <tuple>

namespace ff {
namespace {

struct Listener {
    const Graph& graph;
    const std::filesystem::path& folder;
    std::stop_token stop;
    std::vector<SoundCue> out;
    std::vector<std::tuple<NodeId, double, double, double>> heard;  ///< Para no repetir lo que llega por dos caminos.

    /// `shift`: segundo de la película en el que empieza el tiempo del nodo. Solo
    /// se oye lo que cae entre `from` y `to`.
    void listen(NodeId id, double shift, double from, double to) {
        const std::tuple once(id, shift, from, to);
        if (std::find(heard.begin(), heard.end(), once) != heard.end()) return;
        heard.push_back(once);
        const Node& node = *graph.find(id);
        const NodeType& type = graph.typeOf(node);
        const CookContext c(node.params, {}, folder, stop, {1, graph.timeline().fps}, graph.scriptsAllowed());
        if (type.sound)
            for (SoundCue cue : type.sound(c)) {
                cue.start += shift;
                if (const double early = from - cue.start; early > 0) {
                    if (cue.seconds > 0 && cue.seconds <= early) continue;
                    if (cue.seconds > 0) cue.seconds -= early;
                    cue.skip += early;
                    cue.start = from;
                }
                if (cue.start >= to) continue;
                if (std::isfinite(to) && (cue.seconds <= 0 || cue.start + cue.seconds > to)) cue.seconds = to - cue.start;
                out.push_back(std::move(cue));
            }
        if (!type.spans) {
            for (NodeId input : node.inputs)
                if (input != kNoNode) listen(input, shift, from, to);
            return;
        }
        const double step = c.frameSeconds();
        for (const InputSpan& s : type.spans(c, node.inputs.size())) {
            if (s.input >= node.inputs.size() || node.inputs[s.input] == kNoNode) continue;
            const double begin = shift + (s.start - 1) * step;
            listen(node.inputs[s.input], begin - (s.first - 1) * step, std::max(from, begin), std::min(to, begin + s.length * step));
        }
    }
};

std::string clock(double seconds) {
    const auto ms = int64_t(std::llround(std::max(0., seconds) * 1000));
    char text[32];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d,%03d", int(ms / 3600000), int(ms / 60000 % 60), int(ms / 1000 % 60), int(ms % 1000));
    return text;
}

}  // namespace

std::vector<SoundCue> soundtrack(const Graph& graph, NodeId target, const std::filesystem::path& baseDir, std::stop_token stop) {
    if (!graph.find(target)) return {};
    Listener l{graph, baseDir, std::move(stop), {}, {}};
    l.listen(target, 0, 0, std::numeric_limits<double>::infinity());
    std::stable_sort(l.out.begin(), l.out.end(), [](const SoundCue& a, const SoundCue& b) { return a.start < b.start; });
    // Si una escena se ve en varios planos seguidos, su sonido continúa de uno a otro.
    std::vector<SoundCue> whole;
    for (SoundCue& cue : l.out) {
        const auto before = std::find_if(whole.begin(), whole.end(), [&](const SoundCue& w) {
            return w.file == cue.file && w.who == cue.who && w.text == cue.text && w.volume == cue.volume && !w.loop && w.seconds > 0 &&
                   std::abs(w.start + w.seconds - cue.start) < 1e-3 && std::abs(w.skip + w.seconds - cue.skip) < 1e-3;
        });
        if (before == whole.end()) whole.push_back(std::move(cue));
        else before->seconds = cue.seconds > 0 ? before->seconds + cue.seconds : 0;
    }
    return whole;
}

std::vector<SoundCue> between(const std::vector<SoundCue>& cues, double from, double to) {
    std::vector<SoundCue> out;
    for (SoundCue cue : cues) {
        cue.start -= from;
        if (cue.start >= to - from || (cue.seconds > 0 && cue.start + cue.seconds <= 0)) continue;
        if (cue.start < 0) {
            // Lo que ya ha sonado antes no vuelve a entrar poco a poco.
            if (cue.seconds > 0) cue.seconds += cue.start;
            cue.skip -= cue.start;
            cue.fadeIn = std::max(0., cue.fadeIn + cue.start);
            cue.start = 0;
        }
        out.push_back(std::move(cue));
    }
    return out;
}

std::string subtitles(const std::vector<SoundCue>& cues, double seconds) {
    std::string out;
    int number = 0;
    for (const SoundCue& cue : cues) {
        if (cue.text.empty() || cue.start >= seconds) continue;
        const double end = std::min(seconds, cue.start + (cue.seconds > 0 ? cue.seconds : 3));
        out += std::to_string(++number) + "\n" + clock(cue.start) + " --> " + clock(end) + "\n" + cue.text + "\n\n";
    }
    return out;
}

}  // namespace ff
