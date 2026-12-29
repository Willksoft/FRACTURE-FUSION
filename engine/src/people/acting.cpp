// Lectura de la actuación y plan de los pasos.
#include "people/acting.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ff::people {
namespace {

constexpr float kPiF = float(kPi);
constexpr double kNever = std::numeric_limits<double>::infinity();

/// En minúsculas y sin tildes.
std::string plain(std::string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = uint8_t(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {
            const uint8_t d = uint8_t(text[++i]) & 0xDF;  // sin distinguir mayúsculas
            const uint8_t n = uint8_t(0x80 | (d & 0x1F));
            if (n >= 0x80 && n <= 0x85) out += 'a';
            else if (n >= 0x88 && n <= 0x8B) out += 'e';
            else if (n >= 0x8C && n <= 0x8F) out += 'i';
            else if (n == 0x91) out += 'n';
            else if (n >= 0x92 && n <= 0x96) out += 'o';
            else if (n >= 0x99 && n <= 0x9C) out += 'u';
            else out += '?';
        } else out += c >= 'A' && c <= 'Z' ? char(c + 32) : char(c);
    }
    return out;
}

struct Phrase {
    const char* text;
    Deed deed;
};

constexpr Phrase kPhrases[] = {
    {"de pie", Deed::Stand}, {"se levanta", Deed::Stand}, {"levantate", Deed::Stand}, {"sentado", Deed::Sit}, {"sentada", Deed::Sit}, {"se sienta", Deed::Sit},
    {"anda", Deed::Walk}, {"camina", Deed::Walk}, {"va", Deed::Walk}, {"corre", Deed::Run}, {"mira al frente", Deed::LookAhead}, {"mira", Deed::LookAt}, {"gira", Deed::Turn},
    {"saluda", Deed::Wave}, {"senala", Deed::Point}, {"asiente", Deed::Nod}, {"niega", Deed::Shake}, {"se encoge de hombros", Deed::Shrug}, {"piensa", Deed::Think},
    {"brazos cruzados", Deed::CrossArms}, {"cruza los brazos", Deed::CrossArms}, {"habla", Deed::Talk}, {"brazos sueltos", Deed::LooseArms}, {"baja los brazos", Deed::LooseArms},
    {"tranquilo", Deed::Calm}, {"tranquila", Deed::Calm}, {"alegre", Deed::Happy}, {"contento", Deed::Happy}, {"contenta", Deed::Happy}, {"triste", Deed::Sad},
    {"enfadado", Deed::Angry}, {"enfadada", Deed::Angry}, {"asustado", Deed::Afraid}, {"asustada", Deed::Afraid}, {"sorprendido", Deed::Surprised}, {"sorprendida", Deed::Surprised},
    {"serio", Deed::Serious}, {"seria", Deed::Serious}, {"asco", Deed::Disgust}, {"con asco", Deed::Disgust},
};
constexpr const char* kKnown =
    "Se puede escribir: de pie, sentado, anda X Y Z (o varios puntos seguidos), corre X Y Z, gira 90, mira X Y Z, mira al frente, saluda, señala X Y Z, asiente, niega, se encoge de hombros, "
    "piensa, brazos cruzados, brazos sueltos, habla, alegre, triste, enfadado, asustado, sorprendido, serio, asco y tranquilo";

bool number(std::string word, double& out) {
    std::replace(word.begin(), word.end(), ',', '.');
    const char* from = word.data() + (word.starts_with('+') ? 1 : 0);
    const auto [stop, error] = std::from_chars(from, word.data() + word.size(), out);
    return error == std::errc() && stop == word.data() + word.size() && std::isfinite(out) && std::abs(out) <= 100000;
}

std::vector<std::string> split(std::string_view line) {
    std::vector<std::string> out;
    for (size_t i = 0; i < line.size();) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        const size_t from = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
        if (i > from) out.emplace_back(line.substr(from, i - from));
    }
    return out;
}

/// El ángulo equivalente entre -180° y 180°.
float wrapped(float a) { return a - 2 * kPiF * std::round(a / (2 * kPiF)); }

/// Área de la curva `x²(3-2x)` desde 0: lo recorrido mientras se acelera.
double ramp(double x) { return x <= 0 ? 0 : x >= 1 ? x - 0.5 : x * x * x - x * x * x * x / 2; }

}  // namespace

std::vector<Order> readActing(const std::string& text) {
    std::vector<Order> out;
    size_t line = 0;
    for (size_t at = 0; at <= text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string_view whole = std::string_view(text).substr(at, end - at);
        at = end + 1;
        ++line;
        const auto words = split(whole);
        if (words.empty() || words[0].starts_with('#')) continue;
        const auto wrong = [&](const std::string& why) { throw std::invalid_argument("Actuación, renglón " + std::to_string(line) + ": " + why); };
        Order o;
        if (!number(words[0], o.at)) wrong("empieza por el segundo en que ocurre, como «2 saluda», no por «" + words[0] + "»");
        if (o.at < 0) wrong("el tiempo no puede ser negativo");
        if (words.size() < 2) wrong("falta decir qué hace. " + std::string(kKnown));
        std::string rest;
        for (size_t i = 1; i < words.size(); ++i) rest += (i > 1 ? " " : "") + plain(words[i]);
        const Phrase* best = nullptr;
        size_t length = 0;
        for (const Phrase& p : kPhrases) {
            const std::string_view phrase = p.text;
            if (phrase.size() > length && rest.starts_with(phrase) && (rest.size() == phrase.size() || rest[phrase.size()] == ' ')) best = &p, length = phrase.size();
        }
        if (!best) wrong("no se entiende «" + std::string(words[1]) + "». " + kKnown);
        o.deed = best->deed;
        const std::string name = "«" + std::string(best->text) + "»";
        auto data = split(std::string_view(rest).substr(length));
        if (data.size() >= 2 && data[data.size() - 2] == "en") {
            if (!number(data.back(), o.lasts) || o.lasts <= 0) wrong("detrás de «en» va cuántos segundos tarda, no «" + data.back() + "»");
            data.resize(data.size() - 2);
        }
        std::vector<double> values;
        for (const std::string& word : data) {
            double v = 0;
            if (!number(word, v)) wrong("detrás de " + name + " sobra «" + word + "»");
            values.push_back(v);
        }
        switch (o.deed) {
            case Deed::Walk: case Deed::Run:
                if (values.empty() || values.size() % 3) wrong("detrás de " + name + " van tres números, el punto X Y Z, como «" + std::string(best->text) + " 1,5 0 3», o varios puntos seguidos para dar un rodeo");
                for (size_t i = 0; i < values.size(); i += 3) o.via.emplace_back(float(values[i]), float(values[i + 1]), float(values[i + 2]));
                o.point = o.via.back();
                o.via.pop_back();
                break;
            case Deed::LookAt: case Deed::Point:
                if (values.size() != 3) wrong("detrás de " + name + " van tres números, el punto X Y Z, como «" + std::string(best->text) + " 1,5 0 3»");
                o.point = Vec3(float(values[0]), float(values[1]), float(values[2]));
                break;
            case Deed::Turn:
                if (values.size() != 1) wrong("detrás de «gira» van los grados, como «gira 90»");
                o.amount = values[0];
                break;
            case Deed::Happy: case Deed::Sad: case Deed::Angry: case Deed::Afraid: case Deed::Surprised: case Deed::Serious: case Deed::Disgust:
                if (values.size() > 1 || (values.size() == 1 && (values[0] < 0 || values[0] > 1))) wrong("detrás de " + name + " puede ir su fuerza, de 0 a 1");
                if (!values.empty()) o.amount = values[0];
                break;
            default:
                if (!values.empty()) wrong("detrás de " + name + " no va ningún número");
        }
        out.push_back(o);
        if (out.size() > 2000) wrong("hay demasiadas órdenes");
    }
    std::stable_sort(out.begin(), out.end(), [](const Order& a, const Order& b) { return a.at < b.at; });
    return out;
}

// --- Camino -----------------------------------------------------------------------------

double Path::Leg::pace(double t) const {
    const double u = t - from - delay, total = to - from - delay;
    if (speed <= 0 || u >= total) return 0;
    if (u <= 0) return entry;
    const auto smooth = [](double x) { return x <= 0 ? 0.0 : x >= 1 ? 1.0 : x * x * (3 - 2 * x); };
    return entry + (speed - entry) * smooth(u / up) - speed * smooth((u - (total - down)) / down);
}

void Path::Leg::follow(const std::vector<Vec3>& points) {
    // En cada esquina se da una curva, como hace cualquiera al rodear una mesa.
    route = {points.front()};
    for (size_t i = 1; i + 1 < points.size(); ++i) {
        const Vec3 in = points[i] - points[i - 1], out = points[i + 1] - points[i];
        const float room = std::min({0.45f, in.norm() / 2, out.norm() / 2});
        const Vec3 a = points[i] - in.normalized() * room, b = points[i] + out.normalized() * room;
        for (int k = 0; k <= 8; ++k) {
            const float u = float(k) / 8;
            route.push_back(a * ((1 - u) * (1 - u)) + points[i] * (2 * u * (1 - u)) + b * (u * u));
        }
    }
    route.push_back(points.back());
    along = {0};
    bends.clear();
    float first = 0, last = 0;
    for (size_t i = 1; i < route.size(); ++i) {
        const Vec3 way = route[i] - route[i - 1];
        along.push_back(along.back() + way.norm());
        if (Vec2(way.x(), way.z()).norm() > 1e-4f) {
            const float to = std::atan2(way.x(), way.z());
            if (bends.empty()) first = to;
            last += wrapped(to - first - last);
        }
        bends.push_back(last);
    }
    bends.push_back(last);
}

float Path::Leg::walked(double t) const {
    const float distance = length();
    const double u = t - from - delay, total = to - from - delay;
    if (distance < 1e-6f || speed <= 0 || u <= 0) return 0;
    if (u >= total) return distance;
    const double done = entry * u + (speed - entry) * up * ramp(u / up) - speed * down * ramp((u - (total - down)) / down);
    return float(std::clamp(done, 0.0, double(distance)));
}

Vec3 Path::Leg::place(double t) const {
    if (route.size() < 2) return start;
    const float at = walked(t);
    const size_t k = std::clamp<size_t>(size_t(std::upper_bound(along.begin(), along.end(), at) - along.begin()), 1, route.size() - 1);
    const float piece = along[k] - along[k - 1];
    return piece > 1e-6f ? Vec3(route[k - 1] + (route[k] - route[k - 1]) * ((at - along[k - 1]) / piece)) : route[k];
}

float Path::Leg::facing(double t) const {
    float bend = 0;
    if (route.size() > 2) {
        // El cuerpo empieza a volverse un poco antes de la curva y termina un poco después.
        constexpr int kSide = 8;
        const float at = walked(t) + 0.10f;
        for (int i = -kSide; i <= kSide; ++i) {
            const float x = at + 0.36f * float(i) / kSide;
            const size_t k = x <= 0 ? 0 : std::min(size_t(std::upper_bound(along.begin(), along.end(), x) - along.begin()) - 1, bends.size() - 1);
            bend += bends[k] / (2 * kSide + 1);
        }
        // Al llegar ya mira en la última dirección.
        bend += (bends.back() - bend) * ease((t - (to - 0.5)) / 0.5);
    }
    return heading + bend + turn * ease(turning > 0 ? (t - from) / turning : 1.0);
}

Path::Path(const std::vector<Order>& orders, const Vec3& start, float heading, const Gait& gait) : gait_(gait), start_(start), heading_(heading) {
    for (const Order& o : orders) {
        const double free = std::max(o.at, legs_.empty() ? 0.0 : legs_.back().to);  // cuando termina de andar
        switch (o.deed) {
            case Deed::Walk: case Deed::Run: walkTo(o); break;
            case Deed::Turn: {
                sit(free, false);
                Leg leg;
                leg.from = seats_.empty() ? free : std::max(free, seats_.back().to);
                root(leg.from, leg.start, leg.heading);
                leg.end = leg.start;
                leg.turn = float(std::clamp(o.amount, -3600.0, 3600.0)) * kPiF / 180;
                leg.turning = o.lasts > 0 ? o.lasts : 0.55 + double(std::abs(leg.turn)) / 2.4;
                leg.to = leg.from + leg.turning;
                go(leg);
                break;
            }
            case Deed::Sit: sit(o.at <= 0 && legs_.empty() ? -10 : free, true); break;
            case Deed::Stand: sit(free, false); break;
            default: break;
        }
    }
    makeSteps();
}

void Path::go(Leg leg) { legs_.push_back(leg); }

void Path::sit(double at, bool down) {
    const bool now = !seats_.empty() && seats_.back().down;
    if (now == down) return;
    const double from = seats_.empty() ? at : std::max(at, seats_.back().to);
    seats_.push_back({from, from + (gait_.age > 65 ? 1.8 : 1.35), down});
}

void Path::walkTo(const Order& o) {
    double from = o.at;
    if (!seats_.empty() && seats_.back().down) {
        sit(std::max(from, legs_.empty() ? 0.0 : legs_.back().to), false);
    }
    if (!seats_.empty()) from = std::max(from, seats_.back().to - 0.15);
    if (!legs_.empty() && legs_.back().turn != 0 && legs_.back().speed <= 0) from = std::max(from, legs_.back().to);  // termina de girarse
    if (!legs_.empty()) from = std::max(from, legs_.back().from + 0.3);
    Leg leg;
    leg.from = from;
    root(from, leg.start, leg.heading);
    leg.end = o.point;
    leg.entry = legs_.empty() ? 0.0 : legs_.back().pace(from);
    std::vector<Vec3> points{leg.start};
    for (const Vec3& p : o.via)
        if ((p - points.back()).norm() > 0.05f && (p - leg.end).norm() > 0.05f) points.push_back(p);
    points.push_back(leg.end);
    leg.follow(points);
    const Vec3 way = points[1] - points[0];
    const float distance = leg.length();
    if (distance < 0.02f) return;
    const float flat = Vec2(way.x(), way.z()).norm();
    if (flat > 0.02f) leg.turn = wrapped(std::atan2(way.x(), way.z()) - leg.heading);
    leg.turning = 0.45 + double(std::abs(leg.turn)) / 3.2;
    // Para cambiar de rumbo sobre la marcha hay que frenar.
    if (leg.entry > 0) leg.entry *= std::max(0.05, 0.5 + 0.5 * std::cos(1.25 * std::min(double(std::abs(leg.turn)), 2.5)));
    // Si tiene que darse la vuelta, primero se gira casi del todo.
    leg.delay = leg.entry > 0.2 ? 0 : leg.turning * 0.8 * std::clamp((double(std::abs(leg.turn)) - 0.6) / 1.2, 0.0, 1.0);
    const double size = std::sqrt(double(gait_.leg) / 0.85), old = std::clamp((gait_.age - 55) / 35, 0.0, 1.0);
    const bool asked = o.deed == Deed::Run;
    leg.speed = asked ? 3.1 * size * (1 - 0.35 * old) : 1.28 * size * (1 - 0.35 * old);
    const double settle = asked ? 0.8 : 0.65;
    leg.up = leg.down = settle;
    leg.speed = std::min(leg.speed, std::max(double(distance) / settle, 0.15));  // en un trecho corto no da tiempo a coger velocidad
    leg.entry = std::min(leg.entry, leg.speed * 1.2);
    double total = (double(distance) - (leg.entry - leg.speed) * leg.up / 2) / leg.speed + leg.down / 2;
    if (o.lasts > 0) {
        // Con la hora de llegada fijada, la velocidad es la que haga falta.
        leg.delay = std::min(leg.delay, o.lasts * 0.3);
        leg.turning = std::min(leg.turning, o.lasts * 0.6);
        total = o.lasts - leg.delay;
        leg.up = leg.down = std::min(settle, total * 0.4);
        leg.entry = std::min(leg.entry, 1.8 * double(distance) / total);
        leg.speed = std::max(0.02, (double(distance) - leg.entry * leg.up / 2) / (total - leg.up / 2 - leg.down / 2));
    }
    total = std::max(total, leg.up + leg.down);
    leg.to = from + leg.delay + total;
    leg.run = leg.speed > (asked ? 1.5 : 2.1) * size;
    go(leg);
}

void Path::root(double t, Vec3& place, float& heading) const {
    place = start_;
    heading = heading_;
    for (const Leg& leg : legs_) {
        if (t < leg.from) break;
        const float in = ease((t - leg.from) / 0.7);
        // Al cambiar de rumbo sobre la marcha, el camino viejo se funde con el nuevo.
        place += (leg.place(t) - place) * (leg.entry > 0 ? in : 1.f);
        heading = leg.facing(t);
    }
    // El tramo interrumpido sigue contando mientras se funde: por eso se recorren todos.
}

bool Path::moving(double t) const {
    return std::any_of(legs_.begin(), legs_.end(), [&](const Leg& l) { return t >= l.from && t < l.to; });
}

Vec3 Path::anklePlace(const Vec3& root, float heading, int which, float width) const {
    const float side = which == 0 ? width : -width;
    return root + Vec3(std::cos(heading) * side, 0, -std::sin(heading) * side);
}

void Path::makeSteps() {
    const float standing = 0.062f * gait_.height, walking = 0.026f * gait_.height;
    for (int f = 0; f < 2; ++f) steps_[f].push_back({f, -kNever, -kNever, anklePlace(start_, heading_, f, standing), heading_ + (f == 0 ? 0.14f : -0.14f), 0, 0});
    int next = -1;
    for (size_t i = 0; i < legs_.size(); ++i) {
        const Leg& leg = legs_[i];
        const double until = i + 1 < legs_.size() ? std::min(leg.to, legs_[i + 1].from) : leg.to;
        const bool cut = until < leg.to - 1e-6, flowing = i > 0 && leg.entry > 0;
        double pace = 0.5, air = 0.8;  // lo que dura un paso, y qué parte del siguiente ocupa el pie en el aire
        const double size = double(gait_.leg) / 0.85;
        if (leg.speed > 0) {
            const double usual = (leg.run ? 3.1 : 1.28) * std::sqrt(size);
            const double length = (leg.run ? 1.08 : 0.68) * size * std::sqrt(std::max(leg.speed, 0.3) / usual);
            pace = std::clamp(length / leg.speed, leg.run ? 0.26 : 0.38, 0.75);
            if (leg.run) air = 1.3;
        }
        if (next < 0 || !flowing) next = leg.turn >= 0 ? 0 : 1;
        double at = leg.from;
        if (flowing && !landings_.empty()) at = std::max(at, landings_.back() - pace * (air - 1));
        const double total = leg.to - at;
        // En las curvas los primeros pasos son más cortos.
        const double shorter = flowing ? 0.35 * std::min(double(std::abs(leg.turn)) / 1.5, 1.0) : 0;
        constexpr int kShort = 4;
        const int count = std::max(leg.speed > 0 && double(leg.length()) < 0.25 ? 2 : leg.speed > 0 ? 3 : 2, int(std::lround((total - pace * air) / pace + kShort * shorter)) + 1);
        pace = total / (count - 1 + air - shorter * std::min(count - 1, kShort));
        for (int k = 0; k < count; ++k) {
            Step s;
            s.foot = next;
            const double quick = k < kShort ? 1 - shorter : 1.0;
            s.lift = at + (k - shorter * std::min(k, kShort)) * pace;
            if (cut && s.lift >= until) break;
            // Un pie no se levanta hasta haberse apoyado.
            s.land = s.lift + pace * air * quick;
            s.run = leg.run ? 1.f : 0.f;
            s.push = leg.speed > 0 ? float(std::clamp(leg.pace(s.lift) / leg.speed, 0.0, 1.0)) : 0.f;
            // Se apoya donde estará el cuerpo a la mitad del apoyo.
            const bool last = k >= count - 2 && !cut;
            const double middle = last ? leg.to : std::min((s.land + s.lift + 2 * pace * quick) / 2, leg.to);
            Vec3 place;
            float heading;
            root(middle, place, heading);
            s.ground = anklePlace(place, heading, s.foot, last || leg.speed <= 0 ? standing : walking);
            // Nunca más lejos de lo que da la pierna, ni al posarse ni al despegar.
            for (const double when : {std::min(s.land + pace * (2 - air) * quick, leg.to), s.land}) {
                Vec3 body;
                float ignored;
                root(when, body, ignored);
                const Vec3 out = s.ground - body;
                if (const float most = 0.6f * gait_.leg, length = out.norm(); length > most) s.ground = body + out * (most / length);
            }
            s.heading = heading + (s.foot == 0 ? 1.f : -1.f) * (last ? 0.14f : 0.07f);
            auto& mine = steps_[s.foot];
            s.stride = (s.ground - mine.back().ground).norm() / (2 * 0.68f * float(size));
            if (s.lift < mine.back().land) s.lift = std::min(mine.back().land + 0.02, s.land - 0.1);
            mine.push_back(s);
            landings_.push_back(s.land);
            next = 1 - next;
        }
    }
}

Foot Path::foot(int which, double t) const {
    const auto& list = steps_[which];
    size_t k = 0;
    while (k + 1 < list.size() && t >= list[k + 1].lift) ++k;
    const Step& now = list[k];
    const Step* after = k + 1 < list.size() ? &list[k + 1] : nullptr;
    const auto strength = [](const Step& s) { return std::clamp(s.stride, 0.f, 1.15f); };
    const auto landing = [&](const Step& s) { return s.run > 0 ? 0.05f : -0.36f * std::clamp(strength(s) * 1.2f - 0.2f, 0.f, 1.f); };
    const auto leaving = [&](const Step& s) { return s.run > 0 ? 0.25f + 0.70f * s.push : 0.12f + 0.66f * strength(s); };
    // Lo que tarda en despegar el talón antes de levantar el pie.
    const auto pushing = [](const Step& planted, const Step& next) {
        const double most = next.run > 0 ? 0.18 : 0.32;
        return std::isfinite(planted.land) ? std::max(std::min(most, (next.lift - planted.land) * 0.7), 0.02) : most;
    };
    Foot f;
    if (t >= now.land) {
        f.ground = now.ground;
        f.heading = now.heading;
        const double settle = now.run > 0 ? 0.06 : 0.14;
        f.pitch = landing(now) * (std::isfinite(now.land) ? 1 - ease((t - now.land) / settle) : 0.f);
        f.load = std::isfinite(now.land) ? 0.35f + 0.65f * ease((t - now.land) / 0.16) : 1.f;
        if (after) {
            const double push = pushing(now, *after);
            const double u = (t - (after->lift - push)) / push;
            const float up = leaving(*after) * (u <= 0 ? 0.f : float(u * u * (2 - u)));
            f.pitch += up;
            f.toes = up;
            f.load *= 1 - 0.65f * ease(u);
        }
        return f;
    }
    // En el aire, del apoyo anterior a este.
    const Step& before = list[k - 1];
    const double u = std::clamp((t - now.lift) / (now.land - now.lift), 0.0, 1.0);
    const float go = ease(u) * 0.55f + 0.45f * float(u * u * (3 - 2 * u));
    f.ground = before.ground + (now.ground - before.ground) * go;
    f.heading = before.heading + (now.heading - before.heading) * go;
    const float off = leaving(now), on = landing(now);
    const float early = ease(u / 0.75);
    // El pie sale con la velocidad de giro que traía: frenarlo en seco sacudiría la rodilla.
    const double fade = std::max(1 - u / 0.45, 0.0);
    const float carried = off * float((now.land - now.lift) / pushing(before, now) * u * fade * fade);
    f.pitch = off * (1 - early) + carried + on * ease((u - 0.35) / 0.65);
    f.toes = off * (1 - ease(u / 0.35)) + carried;
    const float hump = float(std::pow(std::sin(kPi * std::pow(u, 0.8)), 2));
    f.lift = hump * (now.run > 0 ? 0.05f + 0.16f * now.push : 0.035f + 0.035f * strength(now)) * gait_.leg / 0.85f;
    if (now.run > 0) f.pitch += 0.75f * now.push * float(std::pow(std::sin(kPi * std::min(u * 1.25, 1.0)), 2));
    f.load = 0.35f * float((1 - 2 * u) * (1 - 2 * u));
    f.air = ease(u * 2.5) * ease((1 - u) * 1.6);
    return f;
}

Stance Path::at(double t) const {
    Stance s;
    root(t, s.root, s.heading);
    for (int f = 0; f < 2; ++f) s.feet[f] = foot(f, t);
    for (size_t i = 0; i < legs_.size(); ++i) {
        const Leg& l = legs_[i];
        if (t < l.from) break;
        const float in = i > 0 && l.entry > 0 ? ease((t - l.from) / 0.5) : 1.f;
        s.speed += (float(l.pace(t)) - s.speed) * in;
        const float running = l.run ? float(std::clamp(l.pace(t) / l.speed, 0.0, 1.0)) : 0.f;
        s.run += (running - s.run) * in;
    }
    if (!landings_.empty() && t > landings_.front() - 0.5) {
        const size_t k = size_t(std::upper_bound(landings_.begin(), landings_.end(), t) - landings_.begin());
        const double from = k > 0 ? landings_[k - 1] : landings_.front() - 0.5, to = k < landings_.size() ? landings_[k] : from + 0.5;
        s.beat = float(double(k) + std::clamp((t - from) / std::max(to - from, 1e-3), 0.0, 1.0));
    }
    for (const Seat& seat : seats_) {
        const double u = std::isfinite(seat.from) ? (t - seat.from) / (seat.to - seat.from) : 1;
        if (u <= 0) break;
        s.sit = seat.down ? ease(u) : 1 - ease(u);
        const double x = std::clamp(u, 0.0, 1.0);
        s.bend = float(std::pow(std::sin(kPi * x), 2)) * 0.62f;
    }
    return s;
}

}  // namespace ff::people
