#include "words.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>

namespace ff::words {

std::string plain(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = uint8_t(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {
            const auto d = uint8_t(text[i + 1] | 0x20);  // mayúsculas y minúsculas se diferencian en ese bit
            char to = 0;
            if (d >= 0xA0 && d <= 0xA5) to = 'a';
            else if (d >= 0xA8 && d <= 0xAB) to = 'e';
            else if (d >= 0xAC && d <= 0xAF) to = 'i';
            else if (d >= 0xB2 && d <= 0xB6) to = 'o';
            else if (d >= 0xB9 && d <= 0xBC) to = 'u';
            else if (d == 0xB1) to = 'n';
            else if (d == 0xA7) to = 'c';
            if (to) {
                out += to;
                ++i;
                continue;
            }
        }
        out += c < 0x80 ? char(std::tolower(c)) : char(c);
    }
    return out;
}

std::string trimmed(std::string_view t) {
    while (!t.empty() && std::isspace(uint8_t(t.front()))) t.remove_prefix(1);
    while (!t.empty() && std::isspace(uint8_t(t.back()))) t.remove_suffix(1);
    return std::string(t);
}

std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> out;
    for (size_t i = 0; i < text.size();) {
        while (i < text.size() && std::isspace(uint8_t(text[i]))) ++i;
        const size_t from = i;
        while (i < text.size() && !std::isspace(uint8_t(text[i]))) ++i;
        if (i > from) out.emplace_back(text.substr(from, i - from));
    }
    return out;
}

std::vector<std::string> lines(std::string_view text) {
    std::vector<std::string> out;
    for (size_t at = 0; at <= text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        out.push_back(trimmed(text.substr(at, end - at)));
        at = end + 1;
    }
    return out;
}

bool has(const std::string& text, std::string_view word) {
    const bool prefix = word.ends_with('*');
    if (prefix) word.remove_suffix(1);
    const auto letter = [](char c) { return std::isalnum(uint8_t(c)) || uint8_t(c) >= 0x80; };
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        const size_t end = at + word.size();
        if ((at == 0 || !letter(text[at - 1])) && (prefix || end >= text.size() || !letter(text[end]))) return true;
    }
    return false;
}

bool hasAny(const std::string& text, std::initializer_list<std::string_view> list) {
    return std::any_of(list.begin(), list.end(), [&](std::string_view w) { return has(text, w); });
}

std::optional<double> number(std::string_view word) {
    std::string w(word);
    std::replace(w.begin(), w.end(), ',', '.');
    if (w.starts_with('+')) w.erase(0, 1);
    double value = 0;
    const auto [end, error] = std::from_chars(w.data(), w.data() + w.size(), value);
    if (w.empty() || error != std::errc() || end != w.data() + w.size() || !std::isfinite(value)) return {};
    return value;
}

std::optional<Vec3> color(std::string_view word) {
    if (word.size() == 7 && word[0] == '#') {
        Vec3 c;
        for (int i = 0; i < 3; ++i) {
            int v = 0;
            const char* from = word.data() + 1 + 2 * i;
            const auto [end, error] = std::from_chars(from, from + 2, v, 16);
            if (error != std::errc() || end != from + 2) return {};
            c[i] = float(v) / 255;
        }
        return c;
    }
    struct Named {
        std::string_view name;
        float r, g, b;
    };
    // Tonos de cosas reales: casi nada es del todo negro, blanco ni puro.
    static constexpr std::array<Named, 42> kNames = {{
        {"blanco", 0.9f, 0.89f, 0.87f}, {"blanca", 0.9f, 0.89f, 0.87f}, {"negro", 0.045f, 0.045f, 0.05f}, {"negra", 0.045f, 0.045f, 0.05f},
        {"gris", 0.45f, 0.45f, 0.46f}, {"plata", 0.78f, 0.78f, 0.8f}, {"plateado", 0.78f, 0.78f, 0.8f}, {"plateada", 0.78f, 0.78f, 0.8f},
        {"rojo", 0.65f, 0.1f, 0.08f}, {"roja", 0.65f, 0.1f, 0.08f}, {"granate", 0.36f, 0.06f, 0.08f}, {"burdeos", 0.36f, 0.06f, 0.08f},
        {"azul", 0.12f, 0.25f, 0.5f}, {"marino", 0.06f, 0.1f, 0.22f}, {"celeste", 0.5f, 0.7f, 0.86f}, {"turquesa", 0.13f, 0.56f, 0.56f},
        {"verde", 0.16f, 0.38f, 0.17f}, {"oliva", 0.33f, 0.35f, 0.17f}, {"amarillo", 0.86f, 0.68f, 0.16f}, {"amarilla", 0.86f, 0.68f, 0.16f},
        {"mostaza", 0.68f, 0.48f, 0.12f}, {"naranja", 0.82f, 0.36f, 0.08f}, {"rosa", 0.83f, 0.5f, 0.56f}, {"fucsia", 0.72f, 0.1f, 0.4f},
        {"morado", 0.3f, 0.13f, 0.4f}, {"morada", 0.3f, 0.13f, 0.4f}, {"violeta", 0.36f, 0.2f, 0.55f}, {"lila", 0.65f, 0.55f, 0.76f},
        {"marron", 0.33f, 0.2f, 0.12f}, {"cafe", 0.3f, 0.18f, 0.11f}, {"beige", 0.76f, 0.68f, 0.54f}, {"beis", 0.76f, 0.68f, 0.54f},
        {"crema", 0.87f, 0.81f, 0.67f}, {"dorado", 0.85f, 0.62f, 0.28f}, {"dorada", 0.85f, 0.62f, 0.28f}, {"oro", 0.85f, 0.62f, 0.28f},
        {"cobre", 0.75f, 0.42f, 0.28f}, {"laton", 0.78f, 0.6f, 0.32f}, {"caqui", 0.52f, 0.46f, 0.3f}, {"terracota", 0.62f, 0.3f, 0.2f},
        {"nogal", 0.3f, 0.18f, 0.1f}, {"roble", 0.6f, 0.43f, 0.27f}}};
    const auto find = [](std::string_view w) -> std::optional<Vec3> {
        for (const Named& n : kNames)
            if (n.name == w) return Vec3(n.r, n.g, n.b);
        return {};
    };
    if (auto c = find(word)) return c;
    if (word.ends_with("es"))
        if (auto c = find(word.substr(0, word.size() - 2))) return c;
    if (word.ends_with('s')) return find(word.substr(0, word.size() - 1));
    return {};
}

}  // namespace ff::words
