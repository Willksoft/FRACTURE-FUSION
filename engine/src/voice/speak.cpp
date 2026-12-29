#include "ff/voice.h"

#include "ff/files.h"
#include "ff/library.h"
#include "ff/node_type.h"
#include "ff/sound.h"
#include "hash.h"
#include "nodes/nodes.h"
#include "sound/resample.h"
#include "voice/align.h"
#include "voice/kokoro.h"
#include "voice/spanish.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace ff {
namespace {

using namespace voice;
using Phone = Speech::Phone;
using Text = std::u32string;

constexpr bool silent(char32_t c) { return std::u32string_view(U" .,;:!?…—").find(c) != std::u32string_view::npos; }

/// Lo último que se ha dicho, para que cada fotograma no vuelva a leer el disco.
class Memory {
public:
    std::shared_ptr<const Speech> find(uint64_t key) {
        const std::lock_guard lock(one_);
        const auto it = all_.find(key);
        if (it == all_.end()) return nullptr;
        std::error_code ignored;
        if (!it->second->file.empty() && !std::filesystem::exists(it->second->file, ignored)) {
            all_.erase(it);
            return nullptr;
        }
        return it->second;
    }
    std::shared_ptr<const Speech> keep(uint64_t key, Speech speech) {
        const std::lock_guard lock(one_);
        if (all_.size() >= 500) all_.clear();
        return all_[key] = std::make_shared<const Speech>(std::move(speech));
    }

private:
    std::mutex one_;
    std::unordered_map<uint64_t, std::shared_ptr<const Speech>> all_;
};
Memory& memory() {
    static Memory m;
    return m;
}

/// Trozos que caben en el modelo, cortados donde menos se nota.
std::vector<Text> pieces(const Text& phones) {
    constexpr size_t kGood = 170;  // unos diez segundos: más largo, el modelo pide más de 1 GB de memoria
    std::vector<Text> out;
    size_t at = 0;
    while (phones.size() - at > kGood) {
        size_t cut = std::u32string_view::npos;
        for (const std::u32string_view marks : {U".!?…", U",;:—", U" "}) {
            cut = phones.find_last_of(marks, at + kGood);
            if (cut != std::u32string_view::npos && cut > at + kGood / 4) break;
            cut = std::u32string_view::npos;
        }
        if (cut == std::u32string_view::npos) cut = at + kGood;
        out.push_back(phones.substr(at, cut + 1 - at));
        at = cut + 1;
        while (at < phones.size() && phones[at] == U' ') ++at;
    }
    if (at < phones.size()) out.push_back(phones.substr(at));
    return out;
}

/// Une las marcas de acento a su vocal y los espacios que no son pausas a sus vecinos.
std::vector<Phone> tidy(const std::vector<Phone>& raw) {
    std::vector<Phone> out;
    float from = -1;
    bool stressed = false;
    for (Phone p : raw) {
        if (p.sound == U'ˈ' || p.sound == U'ˌ') {
            if (from < 0) from = p.start;
            stressed = p.sound == U'ˈ';
            continue;
        }
        if (from >= 0) p.start = from;
        p.stressed = stressed;
        from = -1;
        stressed = false;
        if (silent(p.sound)) {
            p.sound = U' ';
            if (!out.empty() && out.back().sound == U' ') {
                out.back().end = p.end;
                continue;
            }
        }
        out.push_back(p);
    }
    for (size_t i = 0; i < out.size();) {
        if (out[i].sound != U' ' || out[i].end - out[i].start > 0.07f || i == 0 || i + 1 == out.size()) {
            ++i;
            continue;
        }
        const float middle = (out[i].start + out[i].end) / 2;
        out[i - 1].end = out[i + 1].start = middle;
        out.erase(out.begin() + std::ptrdiff_t(i));
    }
    return out;
}

std::vector<float> loudness(const std::vector<float>& samples, int rate) {
    const size_t step = size_t(rate / 100);
    std::vector<float> out(samples.size() / step + 1, 0.f);
    for (size_t i = 0; i < out.size(); ++i) {
        const size_t from = i * step > step ? i * step - step : 0, to = std::min(samples.size(), i * step + 2 * step);
        double sum = 0;
        for (size_t k = from; k < to; ++k) sum += double(samples[k]) * double(samples[k]);
        out[i] = to > from ? float(std::sqrt(sum / double(to - from))) : 0.f;
    }
    std::vector<float> sorted = out;
    std::sort(sorted.begin(), sorted.end());
    const float top = std::max(sorted[sorted.size() * 95 / 100], 1e-4f);
    for (float& v : out) v = std::min(1.f, v / top);
    return out;
}

/// Lo que suele durar cada sonido, para cuando no se puede decir de verdad.
float usual(char32_t sound, bool stressed) {
    if (std::u32string_view(U"aeiou").find(sound) != std::u32string_view::npos) return stressed ? 0.105f : 0.075f;
    switch (sound) {
        case U' ': return 0.f;
        case U',': case U';': case U':': case U'—': return 0.28f;
        case U'.': case U'!': case U'?': case U'…': return 0.5f;
        case U's': case U'θ': case U'ʃ': case U'x': case U'f': return 0.09f;
        case U'ʧ': case U'p': case U't': case U'k': return 0.085f;
        case U'r': return 0.075f;
        case U'ɾ': return 0.035f;
        case U'j': case U'w': case U'ɪ': case U'ʊ': return 0.05f;
        default: return 0.06f;
    }
}

Speech estimated(const Text& phones, double speed) {
    Speech s;
    std::vector<Phone> raw;
    float t = 0.05f;
    bool stressed = false;
    for (size_t i = 0; i < phones.size(); ++i) {
        const char32_t c = phones[i];
        if (c == U'ˈ' || c == U'ˌ') {
            stressed = true;
            continue;
        }
        const float length = i + 1 == phones.size() ? 0.1f : usual(c, stressed) / float(speed);
        raw.push_back({c, t, t + length, stressed});
        stressed = false;
        t += length;
    }
    s.phones = tidy(raw);
    s.seconds = phones.empty() ? 0 : double(t);
    s.loud.assign(size_t(s.seconds * 100) + 1, 0.f);
    for (const Phone& p : s.phones)
        for (size_t k = size_t(p.start * 100); k < std::min(size_t(p.end * 100), s.loud.size()); ++k)
            s.loud[k] = p.sound == U' ' ? 0.f : p.stressed ? 0.9f : 0.6f;
    return s;
}

/// Lo que no se ha usado en tres meses se borra.
void forgetOld(const std::filesystem::path& folder) {
    static std::once_flag once;
    std::call_once(once, [&] {
        const auto limit = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 90);
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            std::error_code ignored;
            if (it->last_write_time(ignored) < limit && !ignored) std::filesystem::remove(it->path(), ignored);
        }
    });
}

std::filesystem::path spokenFolder() { return library::folder() / "voz" / "dichas"; }

std::optional<Speech> fromDisk(const std::filesystem::path& wav, const std::filesystem::path& notes) {
    std::error_code error;
    if (!std::filesystem::exists(wav, error) || !std::filesystem::exists(notes, error)) return {};
    try {
        const auto j = nlohmann::json::parse(readFile(notes));
        Speech s;
        s.file = wav;
        s.seconds = j.at("seconds");
        for (const auto& p : j.at("phones")) {
            const Text sound = decodeUtf8(p.at(0).get<std::string>());
            s.phones.push_back({sound.empty() ? U' ' : sound[0], p.at(1), p.at(2), p.at(3).get<int>() != 0});
        }
        s.loud = j.at("loud").get<std::vector<float>>();
        // Así se sabe que todavía se usa.
        const auto now = std::filesystem::file_time_type::clock::now();
        std::filesystem::last_write_time(wav, now, error);
        std::filesystem::last_write_time(notes, now, error);
        return s;
    } catch (const std::exception&) {
        return {};  // se vuelve a decir
    }
}

Speech synthesized(const Text& phones, const Recipe& recipe, double speed, double pitch, const std::filesystem::path& wav, const std::filesystem::path& notes, std::stop_token stop) {
    // El tono se cambia hablando más despacio y pasando el resultado más deprisa: también
    // cambia el tamaño de la garganta, que es lo que distingue a un niño de un adulto.
    const double shift = std::pow(2, (pitch + recipe.pitch) / 12), pace = std::clamp(speed * recipe.speed / shift, 0.3, 3.);
    // Las duraciones que da el modelo van por detrás de lo que se oye. Medido en las
    // oclusiones de p, t y k, en el centro de las vocales y en el comienzo de las frases.
    constexpr double kLate = 0.055;
    const auto model = Model::open();
    std::vector<float> samples;
    std::vector<Phone> raw;
    for (const Text& piece : pieces(phones)) {
        std::vector<int64_t> tokens;
        Text said;
        for (char32_t c : piece)
            if (const int token = tokenOf(c); token >= 0) {
                tokens.push_back(token);
                said += c;
            }
        if (tokens.empty()) continue;
        const Model::Output part = model->say(tokens, recipe, pace, stop);
        double at = double(samples.size()) / kVoiceRate;
        const double unit = double(kHop) / kVoiceRate;
        said.insert(said.begin(), U' ');
        said += U' ';
        for (size_t i = 0; i < std::min(said.size(), part.durations.size()); ++i) {
            const double end = at + part.durations[i] * unit;
            raw.push_back({said[i], float((at - kLate) / shift), float((end - kLate) / shift), false});
            at = end;
        }
        samples.insert(samples.end(), part.samples.begin(), part.samples.end());
    }
    samples = faster(samples, shift);

    // El modelo deja silencio al principio y al final: la voz tiene que empezar cuando se le dice.
    std::vector<float> level = loudness(samples, kVoiceRate);
    const auto quiet = [](float v) { return v < 0.03f; };
    const auto first = size_t(std::find_if_not(level.begin(), level.end(), quiet) - level.begin());
    const auto last = size_t(level.rend() - std::find_if_not(level.rbegin(), level.rend(), quiet));
    const size_t step = kVoiceRate / 100, from = std::min(samples.size(), (first > 3 ? first - 3 : 0) * step), to = std::max(from, std::min(samples.size(), (last + 10) * step));
    samples = std::vector<float>(samples.begin() + std::ptrdiff_t(from), samples.begin() + std::ptrdiff_t(to));
    const float cut = float(from) / kVoiceRate, length = float(samples.size()) / kVoiceRate;
    for (Phone& p : raw) {
        p.start = std::clamp(p.start - cut, 0.f, length);
        p.end = std::clamp(p.end - cut, 0.f, length);
    }
    std::erase_if(raw, [](const Phone& p) { return p.end <= p.start && silent(p.sound); });
    // Todas las voces, igual de fuertes.
    double power = 0;
    size_t voiced = 0;
    level = loudness(samples, kVoiceRate);
    for (size_t i = 0; i < samples.size(); ++i)
        if (level[std::min(i / step, level.size() - 1)] > 0.15f) power += double(samples[i]) * double(samples[i]), ++voiced;
    float peak = 1e-6f;
    for (float v : samples) peak = std::max(peak, std::abs(v));
    const float gain = std::min(0.95f / peak, float(0.11 / std::sqrt(std::max(power / double(std::max<size_t>(voiced, 1)), 1e-9))));
    for (float& v : samples) v *= gain;

    Speech s;
    s.file = wav;
    s.seconds = double(length);
    s.phones = tidy(raw);
    s.loud = std::move(level);
    nlohmann::json j{{"seconds", s.seconds}, {"phones", nlohmann::json::array()}, {"loud", nlohmann::json::array()}};
    for (const Phone& p : s.phones) j["phones"].push_back({encodeUtf8({&p.sound, 1}), p.start, p.end, int(p.stressed)});
    for (float v : s.loud) j["loud"].push_back(std::round(v * 1000) / 1000);
    std::filesystem::create_directories(wav.parent_path());
    saveWav({kVoiceRate, 1, std::move(samples)}, wav);
    writeFileSafely(notes, j.dump());
    return s;
}

}  // namespace

const std::vector<std::pair<std::string, std::string>>& voices() {
    static const auto all = [] {
        std::vector<std::pair<std::string, std::string>> list;
        for (const Recipe& r : recipes()) list.emplace_back(r.id, r.label);
        return list;
    }();
    return all;
}

bool voiceInstalled() { return installed(); }
int64_t voiceDownloadBytes() { return downloadBytes(); }
void installVoice(const std::function<void(double)>& progress, std::stop_token stop) { install(progress, std::move(stop)); }

std::shared_ptr<const Speech> speak(const VoiceLine& line, std::stop_token stop) {
    const Recipe& recipe = recipeOf(line.voice);
    const double speed = std::clamp(line.speed, 0.25, 4.), pitch = std::clamp(line.pitch, -12., 12.);
    const bool real = installed();
    Hasher h;
    h.add(uint64_t(kVersion));
    h.add(line.text);
    h.add(std::string_view(recipe.id));
    h.add(speed);
    h.add(pitch);
    h.add(line.accent);
    h.add(uint64_t(real));
    h.add(toUtf8(library::folder()));
    if (auto known = memory().find(h.value())) return known;
    const Text phones = spanishPhones(line.text, line.accent == "spain" ? Accent::Spain : Accent::Latin);
    if (!real || phones.empty()) return memory().keep(h.value(), estimated(phones, speed));

    // De una en una: cada una ya usa todo el procesador.
    static std::timed_mutex one;
    std::unique_lock lock(one, std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(50)))
        if (stop.stop_requested()) throw Cancelled{};
    if (auto known = memory().find(h.value())) return known;
    forgetOld(spokenFolder());
    const std::string name = std::to_string(h.value());
    const auto wav = spokenFolder() / (name + ".wav"), notes = spokenFolder() / (name + ".json");
    if (auto known = fromDisk(wav, notes)) return memory().keep(h.value(), std::move(*known));
    return memory().keep(h.value(), synthesized(phones, recipe, speed, pitch, wav, notes, std::move(stop)));
}

double speechSeconds(const std::string& text, const std::string& voice, double speed) {
    try {
        return speak({text, voice, speed})->seconds;
    } catch (const std::exception&) {
        return estimated(spanishPhones(text), std::clamp(speed, 0.25, 4.)).seconds;
    }
}

std::shared_ptr<const Speech> recorded(const std::filesystem::path& file, const std::string& text, std::stop_token stop) {
    Hasher h;
    h.add(toUtf8(file));
    h.add(nodes::stampOf(file));
    h.add(text);
    if (auto known = memory().find(h.value())) return known;
    const Sound sound = loadSound(file);
    std::vector<float> mono(sound.frames());
    for (size_t i = 0; i < mono.size(); ++i)
        for (size_t c = 0; c < size_t(sound.channels); ++c) mono[i] += sound.samples[i * size_t(sound.channels) + c] / float(sound.channels);
    const Hearing hearing = listen(mono, sound.rate);
    Speech s;
    s.file = file;
    s.seconds = sound.seconds();
    s.loud = hearing.loud;
    if (const Text phones = spanishPhones(text); !phones.empty()) s.phones = align(hearing, phones, stop);
    else s.shapes = guessMouth(hearing);
    return memory().keep(h.value(), std::move(s));
}

}  // namespace ff
