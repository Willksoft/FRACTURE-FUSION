#include "formats/usd_layer.h"

namespace ff::formats::usd {

size_t Value::size() const {
    return std::visit([](const auto& v) -> size_t {
        if constexpr (std::is_same_v<std::decay_t<decltype(v)>, std::monostate>) return 0;
        else return v.size();
    }, data);
}

double Value::number(size_t i) const {
    if (const auto* f = std::get_if<std::vector<float>>(&data)) return i < f->size() ? double((*f)[i]) : 0;
    if (const auto* d = std::get_if<std::vector<double>>(&data)) return i < d->size() ? (*d)[i] : 0;
    if (const auto* n = std::get_if<std::vector<int32_t>>(&data)) return i < n->size() ? (*n)[i] : 0;
    return 0;
}

const std::vector<std::string>& Value::texts() const {
    static const std::vector<std::string> none;
    const auto* t = std::get_if<std::vector<std::string>>(&data);
    return t ? *t : none;
}

PrimSpec& PrimSpec::child(const std::string& name) {
    auto& at = children[name];
    if (!at) {
        at = std::make_unique<PrimSpec>();
        order.push_back(name);
    }
    return *at;
}

std::string fullPath(std::string_view path, std::string_view from) {
    std::string out;
    if (!path.starts_with('/')) out = from == "/" ? std::string_view() : from;
    // Las variantes, entre llaves, no cambian de qué objeto se habla.
    std::string clean;
    bool inside = false;
    for (char c : path) {
        if (c == '{') inside = true;
        else if (c == '}') inside = false;
        else if (!inside) clean += c;
    }
    size_t at = 0;
    while (at < clean.size()) {
        const size_t end = std::min(clean.find('/', at), clean.size());
        const std::string_view part = std::string_view(clean).substr(at, end - at);
        at = end + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            const size_t cut = out.rfind('/');
            out.resize(cut == std::string::npos ? 0 : cut);
        } else if (part.starts_with('.')) out += part;  // propiedad del mismo objeto
        else (out += '/') += part;
    }
    return out.empty() ? "/" : out;
}

bool within(std::string_view path, std::string_view base) {
    if (base == "/") return true;
    return path.starts_with(base) && (path.size() == base.size() || path[base.size()] == '/' || path[base.size()] == '.');
}

}  // namespace ff::formats::usd
