#include "ff/screenplay.h"
#include "ff/voice.h"
#include "screenplay/places.h"
#include "screenplay/way.h"
#include "words.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace ff::screenplay {
namespace {

using create::Person;
using words::hasAny;

std::string num(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.2f", v);
    std::string s = text;
    std::replace(s.begin(), s.end(), ',', '.');  // por si el sistema usa coma
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}
std::string num(const Vec3& v) { return num(v.x()) + " " + num(v.y()) + " " + num(v.z()); }

float turnTo(const Vec3& from, const Vec3& to) { return float(std::atan2(to.x() - from.x(), to.z() - from.z()) * 180 / kPi); }
Vec3 facing(float turn) {
    const float a = float(turn * kPi / 180);
    return {std::sin(a), 0, std::cos(a)};
}
Vec3 flat(const Vec3& v) { return {v.x(), 0, v.z()}; }
/// El ángulo equivalente entre -180 y 180.
float wrapped(float degrees) { return degrees - 360 * std::round(degrees / 360); }

/// Dónde está alguien en cada momento de la escena.
struct Pose {
    double time = 0;
    Vec3 at = Vec3::Zero();
    float turn = 0;
    bool seated = false;
};

struct Actor {
    const Person* person = nullptr;
    bool here = false, seated = false;
    Vec3 at = Vec3::Zero();
    float turn = 0;
    Pose first;
    std::vector<Pose> track;
    std::string acting;
    struct Speech {
        double start;
        std::string text;
        double speed;
    };
    std::vector<Speech> says, unseen;
    std::string emotion;

    void order(double time, const std::string& what) { acting += num(time) + " " + what + "\n"; }
    void pose(double time) { track.push_back({time, at, turn, seated}); }
    Pose poseAt(double time) const {
        Pose out = track.empty() ? Pose{0, at, turn, seated} : track.front();
        for (size_t i = 0; i < track.size(); ++i) {
            if (track[i].time > time) {
                if (i > 0) {
                    const float k = float((time - track[i - 1].time) / std::max(1e-6, track[i].time - track[i - 1].time));
                    out.at = track[i - 1].at + (track[i].at - track[i - 1].at) * k;
                }
                break;
            }
            out = track[i];
        }
        return out;
    }
    Vec3 head(double time) const {
        const Pose p = poseAt(time);
        const float h = float(person->height);
        // Sentado, la cabeza queda por detrás de los pies.
        return p.seated ? Vec3(p.at - facing(p.turn) * 0.42f + Vec3(0, 0.46f + 0.43f * h, 0)) : Vec3(p.at + Vec3(0, 0.935f * h, 0));
    }
};

enum class What { Enter, Exit, Sit, Seated, Rise, Approach, Run, Away, Turn, Look, Gesture, Feel };
struct Verb {
    What what;
    std::string_view pattern;
    std::string_view word = "";  ///< Orden del nodo «Persona».
};
constexpr Verb kVerbs[] = {
    {What::Enter, "entra"}, {What::Enter, "entran"}, {What::Enter, "llega"}, {What::Enter, "llegan"}, {What::Enter, "aparece*"},
    {What::Exit, "sale"}, {What::Exit, "salen"}, {What::Exit, "se va"}, {What::Exit, "se van"}, {What::Exit, "se marcha*"}, {What::Exit, "abandona*"},
    {What::Sit, "se sienta*"}, {What::Sit, "toma asiento"}, {What::Seated, "sentad*"},
    {What::Rise, "se levanta*"}, {What::Rise, "se pone de pie"}, {What::Rise, "se ponen de pie"},
    {What::Approach, "se acerca*"}, {What::Approach, "camina*"}, {What::Approach, "va hacia"}, {What::Approach, "van hacia"}, {What::Approach, "avanza*"}, {What::Approach, "se dirige*"},
    {What::Run, "corre*"}, {What::Away, "se aleja*"}, {What::Away, "retrocede*"},
    {What::Turn, "se gira*"}, {What::Turn, "se vuelve*"}, {What::Turn, "se da la vuelta"},
    {What::Look, "mira"}, {What::Look, "miran"}, {What::Look, "observa*"}, {What::Look, "contempla*"},
    {What::Gesture, "saluda*", "saluda"}, {What::Gesture, "senala*", "señala"}, {What::Gesture, "asiente*", "asiente"}, {What::Gesture, "niega*", "niega"},
    {What::Gesture, "se encoge*", "se encoge de hombros"}, {What::Gesture, "piensa*", "piensa"}, {What::Gesture, "pensativ*", "piensa"}, {What::Gesture, "reflexiona*", "piensa"}, {What::Gesture, "duda*", "piensa"},
    {What::Gesture, "cruza los brazos", "brazos cruzados"}, {What::Gesture, "se cruza de brazos", "brazos cruzados"}, {What::Gesture, "brazos cruzados", "brazos cruzados"},
    {What::Feel, "sonri*", "alegre"}, {What::Feel, "rie*", "alegre"}, {What::Feel, "alegr*", "alegre"}, {What::Feel, "feliz", "alegre"}, {What::Feel, "content*", "alegre"}, {What::Feel, "divertid*", "alegre"}, {What::Feel, "emocionad*", "alegre"},
    {What::Feel, "trist*", "triste"}, {What::Feel, "llora*", "triste"}, {What::Feel, "apenad*", "triste"}, {What::Feel, "solloz*", "triste"}, {What::Feel, "abatid*", "triste"},
    {What::Feel, "enfad*", "enfadado"}, {What::Feel, "furios*", "enfadado"}, {What::Feel, "grita*", "enfadado"}, {What::Feel, "enoj*", "enfadado"}, {What::Feel, "molest*", "enfadado"}, {What::Feel, "con rabia", "enfadado"},
    {What::Feel, "asustad*", "asustado"}, {What::Feel, "miedo", "asustado"}, {What::Feel, "nervios*", "asustado"}, {What::Feel, "tiembla*", "asustado"}, {What::Feel, "aterr*", "asustado"}, {What::Feel, "preocupad*", "asustado"},
    {What::Feel, "sorprend*", "sorprendido"}, {What::Feel, "atonit*", "sorprendido"}, {What::Feel, "incredul*", "sorprendido"}, {What::Feel, "boquiabiert*", "sorprendido"},
    {What::Feel, "seri*", "serio"}, {What::Feel, "firme", "serio"}, {What::Feel, "asco", "asco"}, {What::Feel, "repugn*", "asco"}};

/// Dónde aparece una palabra; npos si no está.
size_t find(const std::string& text, std::string_view pattern, size_t from = 0) {
    const bool prefix = pattern.ends_with('*');
    if (prefix) pattern.remove_suffix(1);
    const auto letter = [](char c) { return std::isalnum(uint8_t(c)) != 0; };
    for (size_t at = text.find(pattern, from); at != std::string::npos; at = text.find(pattern, at + 1))
        if ((at == 0 || !letter(text[at - 1])) && (prefix || at + pattern.size() >= text.size() || !letter(text[at + pattern.size()]))) return at;
    return std::string::npos;
}

std::vector<std::string> sentences(const std::string& text) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < text.size(); ++i) {
        out.back() += text[i];
        if ((text[i] == '.' || text[i] == '!' || text[i] == '?' || text[i] == ';') && (i + 1 == text.size() || text[i + 1] == ' ')) out.emplace_back();
    }
    std::vector<std::string> full;
    for (const std::string& s : out)
        if (auto t = words::trimmed(s); t.size() > 1) full.push_back(std::move(t));
    return full;
}

enum class Frame { General, Group, Medium, Close, Extreme, Shoulder };

struct Beat {
    double from = 0, to = 0;
    Frame frame = Frame::General;
    int subject = -1, other = -1;
    bool low = false, high = false, travel = false;
};

class Director {
public:
    Director(const Script& script, const Options& options, const Registry& registry) : script_(script), options_(options), registry_(registry) {
        for (const char* type : {"human", "voice", "room", "furniture", "film", "scene", "merge"})
            if (!registry.find(type)) throw std::runtime_error(std::string("Falta el nodo «") + type + "»");
        film_.graph = Graph(registry);
        film_.notes = script.notes;
    }

    Film run() {
        for (size_t i = 0; i < script_.scenes.size(); ++i)
            if (!script_.scenes[i].lines.empty()) scene(int(i));
        if (film_.shots.empty()) throw std::runtime_error("El guion no tiene ninguna escena con acción o diálogo");
        finish();
        return std::move(film_);
    }

private:
    int find(const std::string& name) const {
        const std::string n = words::plain(name);
        for (size_t i = 0; i < actors_.size(); ++i)
            if (words::plain(actors_[i].person->name) == n) return int(i);
        return -1;
    }

    struct Named {
        int who;
        size_t at;
        bool object;  ///< Va detrás de «a», «de», «con»...
    };
    std::vector<Named> namesIn(const std::string& t) const {
        std::vector<Named> out;
        for (size_t i = 0; i < actors_.size(); ++i) {
            const std::string full = words::plain(actors_[i].person->name), first = words::split(full)[0];
            for (size_t at = screenplay::find(t, first); at != std::string::npos; at = screenplay::find(t, first, at + 1)) {
                const std::string before = t.substr(0, at);
                const auto last = words::split(before);
                out.push_back({int(i), at, !last.empty() && hasAny(last.back(), {"a", "de", "con", "hacia", "junto", "al", "del", "para", "sobre"})});
            }
        }
        std::sort(out.begin(), out.end(), [](const Named& a, const Named& b) { return a.at < b.at; });
        return out;
    }

    double speech(const Person& p, const std::string& text) const {
        const ParamMap v = create::voice(p, *registry_.find("voice"));
        const auto it = v.find("voice");
        const std::string name = it == v.end() ? "" : std::get<std::string>(it->second);
        return options_.speech ? options_.speech(text, name, p.speed) : speechSeconds(text, name, p.speed);
    }

    Vec3 freeStand(int who) {
        // Mejor donde no le tape la cara a nadie: la cámara mira desde el frente.
        for (const bool covers : {false, true})
            for (const Spot& s : place_.stands) {
                const bool bad = std::any_of(actors_.begin(), actors_.end(), [&](const Actor& a) {
                    if (!a.here || &a == &actors_[size_t(who)]) return false;
                    const Vec3 head = a.seated ? Vec3(a.at - facing(a.turn) * 0.42f) : a.at;
                    return (!a.seated && (a.at - s.at).norm() < 0.6f) || (!covers && s.at.z() > head.z() + 0.2f && std::abs(s.at.x() - head.x()) < 0.7f);
                });
                if (!bad) return s.at;
            }
        return place_.stands.back().at + Vec3(0.5f * float(who), 0, 0.6f);
    }
    const Spot* freeSeat(int who) {
        for (const Spot& s : place_.seats)
            if (std::none_of(actors_.begin(), actors_.end(), [&](const Actor& a) { return a.here && &a != &actors_[size_t(who)] && a.seated && (a.at - s.at).norm() < 0.4f; })) return &s;
        return nullptr;
    }
    int partner(int who) const {
        int best = -1;
        float far = 1e9f;
        for (size_t i = 0; i < actors_.size(); ++i)
            if (int(i) != who && actors_[i].here)
                if (const float d = (actors_[i].at - actors_[size_t(who)].at).norm(); d < far) far = d, best = int(i);
        return best;
    }

    /// Pone a alguien en la escena desde el principio.
    void place(int who, bool seated) {
        Actor& a = actors_[size_t(who)];
        if (a.here) return;
        if (const Spot* seat = seated ? freeSeat(who) : nullptr) a.at = seat->at, a.turn = seat->turn, a.seated = true;
        else {
            a.at = freeStand(who);
            a.turn = 0;
            for (const Spot& s : place_.stands)
                if (s.at == a.at) a.turn = s.turn;
        }
        a.here = true;
        a.first = {0, a.at, a.turn, a.seated};
        a.track = {a.first};
        a.acting = a.seated ? "0 sentado\n" : "0 de pie\n";
    }

    /// Los pies de los demás.
    std::vector<Vec3> others(int who) const {
        std::vector<Vec3> out;
        for (size_t i = 0; i < actors_.size(); ++i)
            if (int(i) != who && actors_[i].here) out.push_back(actors_[i].at);
        return out;
    }
    /// Se vuelve hacia un rumbo. En la actuación los giros se cuentan desde donde ya mira.
    void face(int who, float turn, double at) {
        Actor& a = actors_[size_t(who)];
        const float by = wrapped(turn - a.turn);
        a.turn = turn;
        if (std::abs(by) > 4) a.order(at, "gira " + num(by));
    }

    double walk(int who, Vec3 to, double at, bool run, bool faceOther = true, bool exact = false) {
        Actor& a = actors_[size_t(who)];
        if (a.seated) at = rise(who, at);
        to = to.cwiseMax(place_.walkMin).cwiseMin(place_.walkMax);
        to.y() = 0;
        const std::vector<Vec3> people = others(who);
        if (!exact) to = floor_->clear(to, people);
        if ((to - a.at).norm() < 0.15f) return at;
        const Vec3 began = a.at;
        const std::vector<Vec3> way = floor_->route(a.at, to, people);
        float distance = 0;
        std::string points;
        for (size_t i = 0; i < way.size(); ++i) distance += (way[i] - (i ? way[i - 1] : a.at)).norm(), points += num(way[i]) + " ";
        const double seconds = distance / (run ? 3.2 : 1.25) + 0.35;
        a.order(at, std::string(run ? "corre " : "anda ") + points + "en " + num(seconds));
        a.pose(at);
        float done = 0;
        for (const Vec3& p : way) {
            done += (p - a.at).norm();
            if ((p - a.at).norm() > 0.02f) a.turn = turnTo(a.at, p);
            a.at = p;
            a.pose(at + seconds * done / distance);
        }
        sounds_.push_back({at + 0.1, seconds - 0.2, false, std::string(run ? "pasos rapidos en " : "pasos en ") + place_.ground, 0.5});
        const int other = partner(who);
        if (faceOther && other >= 0) {
            // Mientras llega ya mira a quien va a ver, si no lo tiene a la espalda.
            const Vec3 there = actors_[size_t(other)].at;
            if (seconds > 1.2 && std::abs(wrapped(turnTo(began, there) - turnTo(began, way.front()))) < 80) lookAt(who, other, at + 0.35);
            face(who, turnTo(a.at, actors_[size_t(other)].at), at + seconds);
            a.pose(at + seconds + 0.5);
        }
        return at + seconds;
    }
    double rise(int who, double at) {
        Actor& a = actors_[size_t(who)];
        if (!a.seated) return at;
        a.order(at, "de pie");
        a.pose(at);
        a.seated = false;
        const double takes = a.person->age > 65 ? 1.65 : 1.2;
        a.pose(at + takes);
        return at + takes;
    }
    double sit(int who, double at) {
        Actor& a = actors_[size_t(who)];
        if (a.seated) return at;
        const Spot* seat = freeSeat(who);
        if (!seat) return at;
        const Vec3 keep = place_.walkMin;
        place_.walkMin = keep.cwiseMin(seat->at);
        at = walk(who, seat->at, at, false, false, true);
        place_.walkMin = keep;
        face(who, seat->turn, at);
        a.order(at + 0.5, "sentado");
        a.pose(at + 0.5);
        a.seated = true;
        a.pose(at + 1.6);
        return at + 1.7;
    }
    void lookAt(int who, int whom, double at) {
        if (who == whom || who < 0 || whom < 0) return;
        actors_[size_t(who)].order(at, "mira " + num(actors_[size_t(whom)].head(at)));
    }
    void feel(int who, std::string_view what, double at) {
        Actor& a = actors_[size_t(who)];
        if (a.emotion == what) return;
        a.emotion = what;
        a.order(at, a.emotion + " 0.6");
    }

    void beat(Beat b) {
        if (!forced_.empty()) {
            force(b, forced_);
            forced_.clear();
        }
        beats_.push_back(std::move(b));
    }

    /// «PRIMER PLANO DE ANA», «PLANO GENERAL», «CONTRAPICADO DE LUIS»...
    void force(Beat& b, const std::string& text) {
        const std::string t = words::plain(text);
        const auto names = namesIn(t);
        for (const Named& n : names)
            if (actors_[size_t(n.who)].here) {
                if (b.subject != n.who) b.other = b.subject >= 0 ? b.subject : b.other;
                b.subject = n.who;
                break;
            }
        if (b.other == b.subject) b.other = b.subject >= 0 ? partner(b.subject) : -1;
        if (t.find("primerisimo") != std::string::npos || t.find("detalle") != std::string::npos) b.frame = Frame::Extreme;
        else if (t.find("primer plano") != std::string::npos) b.frame = Frame::Close;
        else if (t.find("general") != std::string::npos || t.find("panoramica") != std::string::npos) b.frame = Frame::General;
        else if (t.find("conjunto") != std::string::npos || t.find("americano") != std::string::npos) b.frame = Frame::Group;
        else if (t.find("medio") != std::string::npos) b.frame = Frame::Medium;
        else if (t.find("hombro") != std::string::npos || t.find("escorzo") != std::string::npos) b.frame = Frame::Shoulder;
        b.low |= t.find("contrapicado") != std::string::npos;
        b.high |= !b.low && screenplay::find(t, "picado") != std::string::npos;
        b.travel |= t.find("travelling") != std::string::npos || t.find("camara") != std::string::npos;
        if (b.subject < 0 && b.frame != Frame::General) b.frame = Frame::Group;
        if (b.frame == Frame::Shoulder && b.other < 0) b.frame = Frame::Medium;
    }

    double action(const Line& line, double now) {
        for (const std::string& sentence : sentences(line.text)) {
            const std::string t = words::plain(sentence);
            const auto names = namesIn(t);
            std::vector<std::pair<size_t, const Verb*>> verbs;
            for (const Verb& v : kVerbs)
                if (const size_t at = screenplay::find(t, v.pattern); at != std::string::npos) verbs.emplace_back(at, &v);
            std::stable_sort(verbs.begin(), verbs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            props(t);
            const double start = now;
            double end = now;
            bool moves = false;
            int subject = -1, other = -1;
            const bool opening = beats_.empty();
            for (const auto& [at, verb] : verbs) {
                std::vector<int> doers;
                for (const Named& n : names)
                    if (n.at < at && !n.object && std::find(doers.begin(), doers.end(), n.who) == doers.end()) doers.push_back(n.who);
                // «Entra Luis»: quien lo hace va detrás.
                if (doers.empty() && verb->what != What::Look)
                    for (const Named& n : names)
                        if (n.at > at && !n.object) {
                            doers.push_back(n.who);
                            break;
                        }
                if (doers.empty() && lastSubject_ >= 0) doers = {lastSubject_};
                const size_t stop = t.find_first_of(" ,.", at + verb->pattern.size() - 1);
                const std::string word = t.substr(at, (stop == std::string::npos ? t.size() : stop) - at);
                const bool plural = word.ends_with('n') || word.ends_with('s');
                if (!plural && doers.size() > 1) doers = {doers.back()};
                int target = -1;
                for (const Named& n : names)
                    if (n.at > at && std::find(doers.begin(), doers.end(), n.who) == doers.end() && target < 0) target = n.who;
                double latest = now;
                for (const int who : doers) {
                    lastSubject_ = subject = who;
                    Actor& a = actors_[size_t(who)];
                    double done = now;
                    if (verb->what == What::Enter && !a.here) {
                        a.here = true;
                        a.at = place_.door, a.turn = -90, a.seated = false;
                        a.first = {0, a.at, a.turn, false};
                        a.track = {a.first};
                        a.acting = "0 de pie\n";
                        // Espera fuera de la vista hasta que le toca.
                        if (place_.things[0].type == "room") sounds_.push_back({std::max(0.0, now - 1.2), 0, false, "puerta", 0.45});
                        done = walk(who, freeStand(who), now, false);
                        moves = true;
                        entered_[who] = now;
                    } else if (verb->what == What::Seated) {
                        if (!a.here) place(who, true);
                        else done = sit(who, now);
                    } else {
                        if (!a.here) place(who, false);
                        switch (verb->what) {
                            case What::Sit: done = sit(who, now), moves = true; break;
                            case What::Rise: done = rise(who, now), moves = true; break;
                            case What::Exit:
                                done = walk(who, place_.door, now, false, false), moves = true;
                                left_[who] = done;
                                a.here = false;
                                break;
                            case What::Approach:
                            case What::Run: {
                                Vec3 to = place_.stands[2].at;
                                if (hasAny(t, {"ventana"})) to = Vec3(place_.walkMin.x() + 0.25f, 0, 0.4f);
                                else if (hasAny(t, {"puerta", "salida"})) to = place_.door;
                                const bool nowhere = to == place_.stands[2].at;
                                if (doers.size() > 1) {
                                    // Van juntos, uno al lado del otro.
                                    const auto k = std::find(doers.begin(), doers.end(), who) - doers.begin();
                                    to.x() += 0.85f * (float(k) - 0.5f * float(doers.size() - 1));
                                } else if (target < 0 && nowhere) target = partner(who);
                                if (target >= 0) {
                                    if (!actors_[size_t(target)].here) place(target, false);
                                    const Vec3 there = actors_[size_t(target)].at;
                                    Vec3 back = flat(a.at - there);
                                    // Quedan uno al lado del otro vistos desde la cámara, sin taparse.
                                    const auto room = [&](float x) { return Vec3((there + Vec3(x, 0, 0)).cwiseMax(place_.walkMin).cwiseMin(place_.walkMax)); };
                                    const float depth = std::clamp(back.z(), -0.45f, 0.45f);
                                    float across = back.x() < 0 ? -0.95f : 0.95f;
                                    if (std::abs(room(across).x() - there.x()) < 0.75f && std::abs(room(-across).x() - there.x()) > 0.75f) across = -across;
                                    to = there + Vec3(across, 0, depth);
                                    other = target;
                                }
                                done = walk(who, to, now, verb->what == What::Run), moves = true;
                                break;
                            }
                            case What::Away: {
                                const int from = target >= 0 ? target : partner(who);
                                const Vec3 away = from >= 0 ? Vec3(flat(a.at - actors_[size_t(from)].at).normalized()) : Vec3(Vec3::UnitX());
                                done = walk(who, a.at + away * 1.4f, now, false), moves = true;
                                break;
                            }
                            case What::Turn:
                                face(who, target >= 0 ? turnTo(a.at, actors_[size_t(target)].at) : wrapped(a.turn + 180), now);
                                a.pose(now), a.pose(now + 0.8);
                                done = now + 1;
                                break;
                            case What::Look:
                                if (target >= 0 && actors_[size_t(target)].here) lookAt(who, target, now), other = target;
                                else if (hasAny(t, {"ventana"})) a.order(now, "mira " + num(Vec3(-3.2f, 1.6f, -1)));
                                else if (hasAny(t, {"suelo", "abajo"})) a.order(now, "mira " + num(Vec3(a.at + facing(a.turn) * 1.2f)));
                                else a.order(now, "mira al frente");
                                done = now + 1.4;
                                break;
                            case What::Gesture:
                                a.order(now, std::string(verb->word) + (verb->word == "señala" ? " " + num(target >= 0 ? actors_[size_t(target)].head(now) : Vec3(a.at + facing(a.turn) * 3 + Vec3(0, 1.2f, 0))) : ""));
                                done = now + 1.7;
                                break;
                            case What::Feel:
                                feel(who, verb->word, now);
                                done = now + 1.5;
                                break;
                            default: break;
                        }
                    }
                    latest = std::max(latest, done);
                }
                now = end = std::max(end, latest);
            }
            for (const Named& n : names)
                if (!actors_[size_t(n.who)].here && !left_.count(n.who)) place(n.who, false), subject = subject < 0 ? n.who : subject;
            // Una frase que no mueve a nadie se queda en pantalla lo que se tarda en leerla.
            const double reading = std::clamp(0.28 * double(words::split(sentence).size()) + 0.6, 1.8, 6.0);
            end = std::max(end, start + (moves ? 0.6 : verbs.empty() ? reading : 1.6));
            Beat b{start, end + 0.15, Frame::General, subject, other};
            if (!opening) b.frame = moves ? Frame::Group : subject >= 0 ? Frame::Close : Frame::General;
            beat(b);
            now = end + 0.15;
        }
        return now;
    }

    double dialogue(const Line& line, double now) {
        const int who = find(line.who);
        if (who < 0) return now;
        Actor& a = actors_[size_t(who)];
        const std::string how = words::plain(line.how);
        const double seconds = speech(*a.person, line.text);
        const bool off = hasAny(how, {"v.o*", "voz en off", "off", "en off", "narrador*", "voz*"});
        if (off) {
            a.unseen.push_back({now, line.text, a.person->speed});
            Beat b{now, now + seconds + 0.35, Frame::General, -1, -1};
            beat(b);
            return b.to;
        }
        if (!a.here) place(who, false);
        // La acotación puede traer un ánimo y un gesto.
        int other = partner(who);
        for (const Named& n : namesIn(how))
            if (n.who != who && actors_[size_t(n.who)].here) other = n.who;
        const Verb* mood = nullptr;
        for (const Verb& v : kVerbs)
            if (screenplay::find(how, v.pattern) != std::string::npos) {
                if (v.what == What::Feel && !mood) mood = &v;
                if (v.what == What::Gesture) a.order(now + 0.2, std::string(v.word));
            }
        if (mood) feel(who, mood->word, std::max(0.0, now - 0.25));
        if (other >= 0) {
            // De pie, el cuerpo también se vuelve: nadie habla con el cuello torcido.
            for (const auto& [one, two] : {std::pair{who, other}, std::pair{other, who}}) {
                Actor& p = actors_[size_t(one)];
                const float to = turnTo(p.at, actors_[size_t(two)].at), off = std::abs(wrapped(to - p.turn));
                if (p.seated || off < (one == who ? 35 : 60)) continue;
                p.pose(now);
                face(one, wrapped(to), std::max(0.0, now - 0.2));
                p.pose(now + 0.9);
            }
            lookAt(who, other, now);
            for (size_t i = 0; i < actors_.size(); ++i)
                if (actors_[i].here && int(i) != who) lookAt(int(i), who, now + 0.25);
        } else if (talk_ == 0) a.order(now, "mira al frente");
        if (seconds > 1.6) a.order(now + 0.15, "habla en " + num(std::max(0.8, seconds - 0.6)));
        a.says.push_back({now, line.text, a.person->speed});
        const double end = now + seconds + 0.35;

        Beat b{now, end, Frame::Medium, who, other};
        const bool strong = mood && mood->word != "serio";
        if (other >= 0) b.frame = strong || talk_ >= 4 ? (talk_ % 7 == 6 ? Frame::Group : Frame::Close) : Frame::Shoulder;
        else b.frame = strong || talk_ % 3 == 2 ? Frame::Close : Frame::Medium;
        if (forced_.empty() && other >= 0 && seconds > 6.5) {
            // En una frase larga se ve también a quien escucha.
            const double half = now + seconds * 0.52;
            Beat listen{half, half + 1.9, Frame::Close, other, who}, rest{half + 1.9, end, Frame::Close, who, other};
            b.to = half;
            beat(b), beat(listen), beat(rest);
        } else
            beat(b);
        ++talk_;
        lastSubject_ = who;
        return end;
    }

    /// «Sobre la mesa hay una carta y una vela»: los objetos conocidos se ponen.
    void props(const std::string& t) {
        const size_t at = screenplay::find(t, "hay");
        if (at == std::string::npos) return;
        std::string rest = t.substr(at + 3);
        for (const std::string_view mark : {" y ", ", "})
            for (size_t k; (k = rest.find(mark)) != std::string::npos;) rest.replace(k, mark.size(), "\n");
        for (const std::string& piece : words::lines(rest))
            if (auto made = create::object(piece); made && usedSurfaces_ < place_.surfaces.size()) {
                made->params["position"] = place_.surfaces[usedSurfaces_++];
                std::string name = piece;
                for (const char* article : {"un ", "una ", "unos ", "unas "})
                    if (name.starts_with(article)) name.erase(0, std::string_view(article).size());
                place_.things.push_back({made->type, name, made->params});
            }
    }

    // ---- Cámaras ----

    Vec3 inside(Vec3 v) const { return v.cwiseMax(place_.cameraMin).cwiseMin(place_.cameraMax); }

    /// El lado del eje entre dos personas en el que se queda la cámara toda la escena.
    Vec3 sideOf(int a, int b, const Vec3& way) {
        Vec3 side(-way.z(), 0, way.x());
        if (side.z() < 0) side = -side;
        if (std::abs(side.z()) < 0.35f) {
            // Uno delante del otro: se elige el lado con más sitio y se mantiene.
            const auto key = std::minmax(a, b);
            const Vec3 middle = (actors_[size_t(a)].at + actors_[size_t(b)].at) / 2;
            const auto it = sides_.try_emplace(key, middle.x() > (place_.cameraMin.x() + place_.cameraMax.x()) / 2 ? -1.f : 1.f).first;
            if (side.x() * it->second < 0) side = -side;
        }
        return side;
    }

    /// Metros que separan a dos cabezas en la imagen, a la distancia de la más cercana.
    static float apart(const Vec3& camera, const Vec3& a, const Vec3& b) {
        const Vec3 u = flat(a - camera), v = flat(b - camera);
        const float nu = std::max(u.norm(), 1e-3f), nv = std::max(v.norm(), 1e-3f);
        return std::atan2(std::abs(u.x() * v.z() - u.z() * v.x()), u.dot(v)) * std::min(nu, nv);
    }

    Shot shotOf(const Beat& b, int sceneIndex) {
        Shot s;
        s.scene = sceneIndex;
        s.from = b.from, s.seconds = b.to - b.from;
        const double when = (b.from + b.to) / 2;
        const auto personName = [&](int who) { return actors_[size_t(who)].person->name; };
        std::vector<Vec3> heads;
        std::vector<size_t> who;
        for (size_t i = 0; i < actors_.size(); ++i) {
            const Actor& a = actors_[i];
            if (a.track.empty()) continue;
            if (const auto gone = left_.find(int(i)); gone != left_.end() && gone->second < b.from) continue;
            if (const auto came = entered_.find(int(i)); came != entered_.end() && came->second > when) continue;
            heads.push_back(a.head(when)), who.push_back(i);
        }
        Frame frame = b.frame;
        if (frame == Frame::Group && heads.size() < 2) frame = b.subject >= 0 ? Frame::Medium : Frame::General;
        if (b.subject < 0 || actors_[size_t(b.subject)].track.empty()) frame = frame == Frame::Group ? Frame::Group : Frame::General;
        // Por encima del hombro de quien está sentado no se ve el hombro.
        if (frame == Frame::Shoulder && (b.other < 0 || actors_[size_t(b.other)].track.empty() || std::abs(actors_[size_t(b.other)].head(when).y() - actors_[size_t(b.subject)].head(when).y()) > 0.3f)) frame = Frame::Medium;
        float push = 0.03f;
        if (frame == Frame::General) {
            s.name = "General";
            s.camera = place_.wideCamera, s.target = place_.wideTarget, s.fov = place_.wideFov;
        } else if (frame == Frame::Group) {
            s.name = "Conjunto";
            const size_t people = heads.size();
            // Caben todos, también donde estaban al empezar el plano.
            if (b.subject >= 0) heads.push_back(actors_[size_t(b.subject)].head(b.from)), heads.push_back(actors_[size_t(b.subject)].head(b.to));
            Vec3 lo = heads[0], hi = heads[0];
            for (const Vec3& h : heads) lo = lo.cwiseMin(h), hi = hi.cwiseMax(h);
            s.target = (lo + hi) / 2 - Vec3(0, 0.32f, 0);
            s.fov = 32;
            const float wide = std::max(hi.x() - lo.x() + 1.1f, 1.5f * (hi.y() - lo.y()) + 1.7f);
            const float distance = wide / (2 * std::tan(float(kPi) / 180 * s.fov / 2) * 16 / 9) + (hi.z() - lo.z()) / 2;
            // Desde donde nadie tape a nadie, lo más de frente posible. Cuenta sobre todo cómo acaba el plano.
            float best = -1;
            for (const float x : {0.22f, -0.22f, 0.5f, -0.5f, 0.85f, -0.85f}) {
                const Vec3 camera = inside(s.target + Vec3(x, 0.13f, 1).normalized() * distance);
                float gap = 0.45f;
                for (size_t i = 0; i < people; ++i)
                    for (size_t j = i + 1; j < people; ++j)
                        for (const double t : {when, b.to}) gap = std::min(gap, apart(camera, actors_[who[i]].head(t), actors_[who[j]].head(t)));
                if (gap > best + 0.05f) best = gap, s.camera = camera;
            }
            s.aperture = 0.006f;
        } else {
            const Actor& a = actors_[size_t(b.subject)];
            const Vec3 head = a.head(when);
            Vec3 way = b.other >= 0 && !actors_[size_t(b.other)].track.empty() ? flat(actors_[size_t(b.other)].head(when) - head) : facing(a.poseAt(when).turn);
            if (way.norm() < 0.05f) way = Vec3::UnitZ();
            way.normalize();
            const bool alone = b.other < 0;
            const Vec3 side = alone ? Vec3(Vec3(way.z() > 0.8f ? 0.55f : way.x() * 0.2f, 0, 1).normalized()) : sideOf(b.subject, b.other, way);
            if (frame == Frame::Shoulder) {
                s.name = personName(b.subject) + ", sobre el hombro de " + personName(b.other);
                const Vec3 close = actors_[size_t(b.other)].head(when);
                s.camera = close + way * 0.62f + side * 0.42f + Vec3(0, 0.07f, 0);
                s.target = head - Vec3(0, 0.08f, 0) + side * 0.02f - Vec3(0, 0.03f, 0);
                const float distance = (s.camera - s.target).norm();
                s.fov = std::clamp(2 * std::atan(0.42f / distance) * 180 / float(kPi), 14.f, 40.f);
                s.aperture = 0.012f;
            } else {
                float distance = 1.95f, drop = 0.26f, height = 0.40f;
                s.name = "Plano medio de " + personName(b.subject);
                s.aperture = 0.010f;
                if (frame == Frame::Close) distance = 1.45f, drop = 0.05f, height = 0.215f, s.name = "Primer plano de " + personName(b.subject), s.aperture = 0.011f, push = 0.05f;
                if (frame == Frame::Extreme) distance = 1.1f, drop = 0.0f, height = 0.105f, s.name = "Primerísimo plano de " + personName(b.subject), s.aperture = 0.009f, push = 0.05f;
                const Vec3 from = (way * (alone ? 0.9f : 0.78f) + side * (alone ? 0.35f : 0.66f)).normalized();
                // Aire hacia donde mira.
                s.target = head - Vec3(0, drop, 0) + way * (alone ? 0.f : 0.09f * height / 0.215f);
                s.camera = head + from * distance + Vec3(0, b.low ? -0.55f : b.high ? 0.6f : 0.02f, 0);
                // Si alguien queda delante de la cámara, se aparta hacia el lado.
                for (size_t i = 0; i < actors_.size(); ++i)
                    if (int(i) != b.subject && !actors_[i].track.empty())
                        if (const Vec3 h = actors_[i].head(when); h.y() > s.camera.y() - 0.3f && flat(h - s.camera).norm() < 0.5f) s.camera += side * (0.55f - flat(h - s.camera).norm());
                s.camera = inside(s.camera);
                // Nadie se queda entre la cámara y la cara.
                for (int tries = 0; tries < 10; ++tries) {
                    const bool hidden = std::any_of(actors_.begin(), actors_.end(), [&](const Actor& o) {
                        if (&o == &a || o.track.empty()) return false;
                        const Vec3 h = o.head(when);
                        // Por encima de quien está sentado se ve bien.
                        const float part = flat(h - s.camera).norm() / std::max(flat(head - s.camera).norm(), 1e-3f);
                        if (h.y() + 0.2f < s.camera.y() + (head.y() - 0.15f - s.camera.y()) * part) return false;
                        return flat(h - s.camera).norm() < flat(head - s.camera).norm() && apart(s.camera, head, h) < 0.36f;
                    });
                    if (!hidden) break;
                    s.camera = inside(s.camera + side * 0.18f);
                }
                s.fov = std::clamp(2 * std::atan(height / (s.camera - s.target).norm()) * 180 / float(kPi), 8.f, 55.f);
            }
        }
        s.camera = inside(s.camera);
        if (b.travel) push = 0.18f;
        // La cámara nunca está clavada: se acerca despacio.
        s.cameraEnd = s.seconds > 1.5 ? Vec3(s.camera + (s.target - s.camera) * push * float(std::clamp(s.seconds / 4, 0.5, 1.5))) : s.camera;
        return s;
    }

    // ---- Nodos ----

    NodeId add(std::string_view type, const std::string& name, const ParamMap& params, float x, float y) {
        Graph& g = film_.graph;
        const NodeId id = g.addNode(type, x, y);
        if (!name.empty()) g.setName(id, name);
        for (const auto& [key, value] : params)
            if (registry_.find(type)->findParam(key)) g.setParam(id, key, value);
        return id;
    }

    void scene(int index) {
        const Scene& scene = script_.scenes[size_t(index)];
        const std::string title = "Escena " + std::to_string(++sceneCount_);
        place_ = placeFor(scene.place, scene.time, scene.inside);
        floor_ = Floor::of(place_, registry_);
        if (place_.guessed) film_.notes.push_back("No hay un decorado hecho para «" + scene.place + "»: se ha usado el más parecido. Puedes cambiar sus nodos o pedirle a la IA uno nuevo.");
        actors_.clear(), beats_.clear(), entered_.clear(), left_.clear(), sides_.clear(), forced_.clear(), sounds_.clear();
        for (const Person& p : script_.cast) {
            Actor a;
            a.person = &p;
            actors_.push_back(std::move(a));
        }
        lastSubject_ = -1, talk_ = 0, usedSurfaces_ = 0;

        // Quien habla sin que nadie diga que entra ya estaba allí, y sentado si alguien lo dice.
        std::set<int> later;
        for (const Line& l : scene.lines) {
            const std::string t = words::plain(l.text);
            if (l.type == LineType::Action)
                for (const Named& n : namesIn(t)) {
                    if (actors_[size_t(n.who)].here || later.count(n.who)) continue;
                    const std::string mine = [&] {
                        for (const std::string& s : sentences(l.text))
                            if (const std::string q = words::plain(s); !namesIn(q).empty() && std::any_of(namesIn(q).begin(), namesIn(q).end(), [](const Named&) { return true; }))
                                for (const Named& m : namesIn(q))
                                    if (m.who == n.who) return q;
                        return t;
                    }();
                    if (hasAny(mine, {"entra", "entran", "llega", "llegan", "aparece*"}) && !n.object) later.insert(n.who);
                    else place(n.who, hasAny(mine, {"sentad*"}));
                }
            if (l.type == LineType::Dialogue)
                if (const int who = find(l.who); who >= 0 && !actors_[size_t(who)].here && !later.count(who) && !hasAny(words::plain(l.how), {"v.o*", "off", "voz*", "narrador*"})) place(who, false);
        }
        // Se miran desde el principio.
        for (size_t i = 0; i < actors_.size(); ++i)
            if (Actor& a = actors_[i]; a.here && !a.seated)
                if (const int other = partner(int(i)); other >= 0) a.turn = turnTo(a.at, actors_[size_t(other)].at), a.first.turn = a.turn, a.track = {a.first};

        double now = 0;
        std::string ending;
        for (const Line& line : scene.lines) {
            if (line.type == LineType::Action) now = action(line, now);
            else if (line.type == LineType::Dialogue) {
                if (beats_.empty()) {
                    // Primero se enseña el sitio.
                    if (forced_.empty()) beats_.push_back({0, 1.9, Frame::General, -1, -1}), now = 1.9;
                    else now = 0.4;
                }
                now = dialogue(line, now);
            } else if (line.type == LineType::Shot) forced_ = line.text;
            else if (line.type == LineType::Transition) ending = words::plain(line.text);
            else sounds_.push_back({now, 0, line.type == LineType::Music, line.text, 1});
        }
        if (!forced_.empty()) {
            const std::string t = words::plain(forced_);
            const auto names = namesIn(t);
            beat({now, now + 2.2, Frame::General, names.empty() ? -1 : names[0].who, -1});
            now += 2.2;
        }
        if (beats_.empty()) return;
        beats_.back().to += 0.7;
        beats_.front().from = 0;

        // Dos planos iguales seguidos son uno, y ninguno dura menos de un segundo.
        std::vector<Beat> joined;
        for (const Beat& b : beats_) {
            if (!joined.empty()) {
                Beat& last = joined.back();
                const bool same = last.frame == b.frame && last.subject == b.subject && last.low == b.low && last.high == b.high && b.frame != Frame::Group;
                if (same || b.to - b.from < 1.0) {
                    last.to = b.to;
                    continue;
                }
            }
            joined.push_back(b);
        }
        for (size_t i = 0; i + 1 < joined.size(); ++i) joined[i].to = joined[i + 1].from;

        build(title, index, joined, ending);
    }

    void build(const std::string& title, int index, const std::vector<Beat>& beats, const std::string& ending) {
        Graph& g = film_.graph;
        const float left = float(sceneCount_ - 1) * 1500;
        float x = left;
        const NodeId world = add("merge", title + ": todo", {}, left + 600, 560);
        const NodeId set = add("merge", title + ": decorado", {}, left + 250, 380);
        size_t slot = 0;
        for (const Place::Thing& t : place_.things) {
            const NodeId id = add(t.type, t.name, t.params, x, slot % 2 ? 160.f : 60.f);
            g.connect(id, set, slot++);
            x += 90;
        }
        slot = 0;
        g.connect(set, world, slot++);
        x = std::max(x + 60, left + 600);
        for (size_t i = 0; i < actors_.size(); ++i) {
            const Actor& a = actors_[i];
            NodeId said = kNoNode;
            float y = -60;
            const auto speak = [&](const std::vector<Actor::Speech>& list) {
                NodeId last = kNoNode;
                for (const Actor::Speech& s : list) {
                    ParamMap v = create::voice(*a.person, *registry_.find("voice"));
                    v["text"] = s.text, v["start"] = s.start;
                    const NodeId id = add("voice", "Voz de " + a.person->name, v, x, y);
                    if (last != kNoNode) g.connect(last, id, 0);
                    last = id;
                    y += 90;
                }
                return last;
            };
            said = speak(a.says);
            if (const NodeId unseen = speak(a.unseen); unseen != kNoNode) g.connect(unseen, world, slot++);
            if (a.track.empty()) {
                if (!a.unseen.empty()) x += 170;
                continue;
            }
            if (words::hasAny(a.person->words, {"barba", "barbud*", "bigot*"}) && a.person->words.find("sin barba") == std::string::npos) film_.notes.push_back("«" + a.person->name + "» sale sin barba ni bigote: todavía no se pueden poner.");
            ParamMap look = create::look(*a.person, *registry_.find("human"));
            look["position"] = a.first.at, look["turn"] = double(a.first.turn), look["acting"] = a.acting;
            const NodeId id = add("human", a.person->name, look, x, std::max(y + 20, 380.f));
            if (said != kNoNode) g.connect(said, id, 0);
            g.connect(id, world, slot++);
            x += 190;
        }
        int number = 0;
        for (const Beat& b : beats) {
            Shot s = shotOf(b, index);
            if (++number == 1) s.entry = film_.shots.empty() ? "negro 1.2" : nextEntry_.empty() ? "negro 0.8" : nextEntry_;
            ParamMap p = place_.light;
            p["camera"] = s.camera, p["target"] = s.target, p["fov"] = double(s.fov), p["aperture"] = double(s.aperture);
            const NodeId id = add("scene", title + ", plano " + std::to_string(number) + ": " + s.name, p, left + float(number - 1) * 190, 740 + float(number % 2) * 40);
            g.connect(world, id, 0);
            if (s.cameraEnd != s.camera) {
                // Las claves van en el tiempo de la escena, que es el que ve cada plano.
                g.setKey(id, "camera", int(std::lround(s.from * options_.fps)) + 1, s.camera);
                g.setKey(id, "camera", int(std::lround((s.from + s.seconds) * options_.fps)) + 1, s.cameraEnd);
            }
            shots_.push_back(id);
            film_.shots.push_back(std::move(s));
        }
        double length = 0;
        for (const Beat& b : beats) length = std::max(length, b.to);
        for (Heard h : sounds_) h.start += film_.seconds, heard_.push_back(std::move(h));
        if (!place_.ambience.empty()) heard_.push_back({film_.seconds, length, false, place_.ambience, 0.35});
        film_.seconds += length;
        nextEntry_ = ending.starts_with("cort") ? "corte" : ending.starts_with("encaden") || ending.starts_with("disolv") || (ending.starts_with("fund") && ending.find("negro") == std::string::npos) ? "fundido 1" : ending.empty() ? "" : "negro 1.5";
        lastEnding_ = ending;
    }

    void finish() {
        Graph& g = film_.graph;
        std::string text;
        double total = 0;
        for (const Shot& s : film_.shots) {
            // En fotogramas enteros, para que imagen y voz no se separen.
            const double fps = options_.fps, from = std::round(s.from * fps) / fps, seconds = std::max(1.0, std::round((s.from + s.seconds) * fps) - std::round(s.from * fps)) / fps;
            char line[96];
            std::snprintf(line, sizeof line, "%.4f %s desde %.4f\n", seconds, s.entry.c_str(), from);
            text += line;
            total += seconds;
        }
        std::replace(text.begin(), text.end(), ',', '.');
        film_.seconds = total;
        const std::string title = script_.title.empty() ? "Película" : script_.title;
        NodeId last = add("film", title, {{"shots", text}, {"fade_out", lastEnding_.find("negro") != std::string::npos || lastEnding_.starts_with("fin") ? 1.5 : 0.0}}, 600, 1000);
        for (size_t i = 0; i < shots_.size(); ++i) g.connect(shots_[i], last, i);
        float y = 1120;
        for (const Heard& h : heard_) {
            const auto made = create::sound(h.what, h.music);
            if (!made) {
                film_.notes.push_back("No sé hacer el sonido «" + h.what + "». Pon un archivo: «SONIDO: puerta.wav».");
                continue;
            }
            ParamMap p = made->params;
            p["start"] = h.start;
            if (h.volume != 1) p["volume"] = h.volume;
            if (h.seconds > 0) p["seconds"] = h.seconds;
            else if (h.music) p["seconds"] = std::max(1.0, total - h.start);
            const NodeId id = add(made->type, made->name, p, 600, y);
            if (!g.connect(last, id, 0)) continue;
            last = id;
            y += 90;
        }
        g.setTimeline({std::max(1, int(std::lround(total * options_.fps))), options_.fps});
        g.setDisplayNode(last);
    }

    struct Heard {
        double start, seconds;
        bool music;
        std::string what;
        double volume;
    };

    const Script& script_;
    const Options& options_;
    const Registry& registry_;
    Film film_;
    Place place_;
    std::shared_ptr<const Floor> floor_;
    std::vector<Actor> actors_;
    std::vector<Beat> beats_;
    std::map<int, double> entered_, left_;
    std::map<std::pair<int, int>, float> sides_;
    std::string forced_, nextEntry_, lastEnding_;
    std::vector<NodeId> shots_;
    std::vector<Heard> heard_, sounds_;  ///< De toda la película y de la escena.
    int lastSubject_ = -1, talk_ = 0, sceneCount_ = 0;
    size_t usedSurfaces_ = 0;
};

}  // namespace

Film direct(const Script& script, const Options& options, const Registry& registry) { return Director(script, options, registry).run(); }

}  // namespace ff::screenplay
