// USD en texto (.usda).
#include "formats/usd_layer.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace ff::formats::usd {
namespace {

/// Qué números lleva un tipo de USD: cuántos por elemento y cómo guardarlos.
struct Shape {
    enum class Store { Float, Double, Int, Text } store = Store::Double;
    bool quat = false;
};
Shape shapeOf(std::string_view type) {
    if (type.ends_with("[]")) type.remove_suffix(2);
    Shape s;
    s.quat = type.starts_with("quat");
    const auto is = [&](std::initializer_list<std::string_view> starts) {
        return std::any_of(starts.begin(), starts.end(), [&](std::string_view t) { return type.starts_with(t); });
    };
    if (is({"int64", "uint", "double", "matrix", "timecode", "frame4d"}) || type.ends_with('d')) s.store = Shape::Store::Double;
    else if (is({"int", "bool", "uchar"})) s.store = Shape::Store::Int;
    else if (is({"token", "string", "asset", "pathExpression", "opaque"})) s.store = Shape::Store::Text;
    else if (is({"float", "half", "color", "normal", "point", "vector", "texCoord", "quat"})) s.store = Shape::Store::Float;
    return s;
}

class TextReader {
public:
    explicit TextReader(std::string_view text) : text_(text), layer_(std::make_shared<Layer>()) {}

    std::shared_ptr<Layer> read() {
        const size_t line = std::min(text_.find('\n'), text_.size());
        if (!text_.starts_with("#usda ")) throw CookError("El archivo no es un USD en texto");
        at_ = line;
        if (peek() == '(') readLayerMeta();
        while (peek()) {
            if (peek() == ';') ++at_;
            else readPrimItem(layer_->root, "/", 0);
        }
        return layer_;
    }

private:
    [[noreturn]] void damaged() const {
        const auto line = 1 + std::count(text_.begin(), text_.begin() + std::ptrdiff_t(std::min(at_, text_.size())), '\n');
        throw CookError(std::string(kDamaged) + " en la línea " + std::to_string(line));
    }

    // --- Palabras

    void skip() {
        while (at_ < text_.size()) {
            const char c = text_[at_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++at_;
            else if (c == '#' || text_.substr(at_, 2) == "//") at_ = std::min(text_.find('\n', at_), text_.size());
            else if (text_.substr(at_, 2) == "/*") {
                const size_t end = text_.find("*/", at_ + 2);
                if (end == std::string_view::npos) damaged();
                at_ = end + 2;
            } else break;
        }
    }
    /// La siguiente letra que importa, o 0 al final.
    char peek() {
        skip();
        return at_ < text_.size() ? text_[at_] : '\0';
    }
    bool accept(char c) {
        if (peek() != c) return false;
        ++at_;
        return true;
    }
    void expect(char c) {
        if (!accept(c)) damaged();
    }
    static bool isWord(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == '|' || c == '-' || uint8_t(c) >= 128; }
    std::string_view word() {
        skip();
        const size_t first = at_;
        while (at_ < text_.size() && isWord(text_[at_])) ++at_;
        if (at_ == first) damaged();
        return text_.substr(first, at_ - first);
    }
    std::string_view peekWord() {
        const size_t back = at_;
        const char c = peek();
        const auto out = c && isWord(c) ? word() : std::string_view();
        at_ = back;
        return out;
    }
    bool acceptWord(std::string_view w) {
        if (peekWord() != w) return false;
        word();
        return true;
    }
    std::string_view until(std::string_view mark) {
        const size_t end = text_.find(mark, at_);
        if (end == std::string_view::npos) damaged();
        const auto out = text_.substr(at_, end - at_);
        at_ = end + mark.size();
        return out;
    }
    std::string string() {
        skip();
        if (at_ >= text_.size() || (text_[at_] != '"' && text_[at_] != '\'')) damaged();
        const char q = text_[at_];
        const std::string three(3, q);
        const bool isLong = text_.substr(at_, 3) == three;
        at_ += isLong ? 3 : 1;
        std::string out;
        while (true) {
            if (at_ >= text_.size() || (!isLong && text_[at_] == '\n')) damaged();
            if (isLong ? text_.substr(at_, 3) == three : text_[at_] == q) break;
            char c = text_[at_++];
            if (c == '\\' && at_ < text_.size()) {
                c = text_[at_++];
                if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
                else if (c == 'r') c = '\r';
                else if (c == 'x') {
                    int value = 0;
                    const auto [end, error] = std::from_chars(text_.data() + at_, text_.data() + std::min(at_ + 2, text_.size()), value, 16);
                    at_ = size_t(end - text_.data());
                    c = char(value);
                }
            }
            out += c;
        }
        at_ += isLong ? 3 : 1;
        return out;
    }
    std::string asset() {
        expect('@');
        if (text_.substr(at_, 2) != "@@") return std::string(until("@"));
        at_ += 2;
        std::string out(until("@@@"));
        // Dentro, tres arrobas se escriben con una barra delante.
        while (out.ends_with('\\')) {
            out.back() = '@';
            (out += "@@") += until("@@@");
        }
        return out;
    }
    std::string path(std::string_view from) {
        expect('<');
        return fullPath(until(">"), from);
    }
    double number() {
        skip();
        if (at_ < text_.size() && text_[at_] == '+') ++at_;
        double v = 0;
        const auto [end, error] = std::from_chars(text_.data() + at_, text_.data() + text_.size(), v);
        if (error == std::errc::invalid_argument) damaged();
        at_ = size_t(end - text_.data());
        return v;
    }

    // --- Valores

    struct Builder {
        Shape shape;
        Value value;
        size_t letters = 0;
        std::vector<float> f;
        std::vector<double> d;
        std::vector<int32_t> i;
        std::vector<std::string> t;
        size_t size() const { return f.size() + d.size() + i.size() + t.size(); }
    };

    void leaf(Builder& b) {
        const char c = peek();
        if (c == '"' || c == '\'' || c == '@' || c == '<') {
            b.t.push_back(c == '@' ? asset() : c == '<' ? path(here_) : string());
        } else if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || peekWord() == "inf" || peekWord() == "nan") {
            const double v = number();
            if (b.shape.store == Shape::Store::Float) b.f.push_back(float(v));
            else if (b.shape.store == Shape::Store::Int) b.i.push_back(v > -2147483649. && v < 2147483648. ? int32_t(v) : 0);
            else b.d.push_back(v);
        } else {
            const auto w = word();
            if (w == "true" || w == "false" || w == "True" || w == "False") {
                const bool on = w[0] == 't' || w[0] == 'T';
                if (b.shape.store == Shape::Store::Float) b.f.push_back(on);
                else if (b.shape.store == Shape::Store::Int) b.i.push_back(on);
                else b.d.push_back(on);
            } else b.t.emplace_back(w);
        }
    }
    void element(Builder& b, int depth = 0) {
        if (!accept('(')) return leaf(b);
        if (depth > 3) damaged();
        while (!accept(')')) {
            element(b, depth + 1);
            if (!accept(',') && peek() != ')') damaged();
        }
    }
    ValuePtr value(const Shape& shape) {
        Builder b;
        b.shape = shape;
        if (accept('[')) {
            b.value.array = true;
            bool isFirst = true;
            while (!accept(']')) {
                element(b);
                if (std::exchange(isFirst, false)) b.value.width = std::max<size_t>(1, b.size());
                if (!accept(',') && peek() != ']') damaged();
            }
        } else if (acceptWord("None") || acceptWord("AnimationBlock")) {
            return std::make_shared<Value>();
        } else {
            element(b);
            b.value.width = std::max<size_t>(1, b.size());
        }
        if (b.size() % b.value.width) damaged();
        if (!b.t.empty() && b.t.size() != b.size()) damaged();
        if (!b.t.empty() || shape.store == Shape::Store::Text) b.value.data = std::move(b.t);
        else if (shape.store == Shape::Store::Float) b.value.data = std::move(b.f);
        else if (shape.store == Shape::Store::Int) b.value.data = std::move(b.i);
        else b.value.data = std::move(b.d);
        b.value.quat = shape.quat && b.value.width == 4;
        return std::make_shared<Value>(std::move(b.value));
    }
    std::string textValue() { return value({Shape::Store::Text})->text(); }
    std::optional<double> numberValue() {
        const auto v = value({});
        return v->blocked() || !std::isfinite(v->number(0)) ? std::nullopt : std::optional(v->number(0));
    }

    /// Pasa por encima de un valor que no interesa.
    void ignoreValue() {
        std::string open;
        do {
            const char c = peek();
            if (c == '\0') damaged();
            if (c == '[' || c == '(' || c == '{') {
                open += c == '[' ? ']' : c == '(' ? ')' : '}';
                ++at_;
            } else if (c == ']' || c == ')' || c == '}') {
                if (open.empty() || open.back() != c) damaged();
                open.pop_back();
                ++at_;
            } else if (c == '"' || c == '\'') string();
            else if (c == '@') asset();
            else if (c == '<') path("/");
            else if (isWord(c)) word();
            else ++at_;
        } while (!open.empty());
        // Una referencia puede llevar detrás el objeto y el tiempo.
        while (peek() == '<' || peek() == '.') peek() == '<' ? void(path("/")) : void((++at_, word()));
    }

    /// `[a, b]`, `a` o `None`, con un elemento por llamada.
    template <class F>
    void list(F&& each) {
        if (acceptWord("None")) return;
        if (!accept('[')) return each();
        while (!accept(']')) {
            each();
            if (!accept(',') && peek() != ']') damaged();
        }
    }
    template <class T>
    static std::vector<T>& part(ListEdit<T>& edit, std::string_view op) {
        if (op == "prepend") return edit.prepended;
        if (op == "append") return edit.appended;
        if (op == "add") return edit.added;
        if (op == "delete") return edit.deleted;
        if (op == "reorder") return edit.ordered;
        edit.whole = true;
        edit.items.clear();
        return edit.items;
    }
    std::string_view listOp() {
        const auto w = peekWord();
        if (w != "prepend" && w != "append" && w != "add" && w != "delete" && w != "reorder") return {};
        return word();
    }

    // --- Datos entre paréntesis

    /// Llama a `each(operación, nombre)` con el valor pendiente de leer. Si devuelve falso, se ignora.
    template <class F>
    void meta(F&& each) {
        expect('(');
        while (!accept(')')) {
            if (accept(';') || accept(',')) continue;
            if (peek() == '"' || peek() == '\'') {
                string();
                continue;
            }
            const auto op = listOp();
            const std::string name(word());
            expect('=');
            if (!each(op, name)) ignoreValue();
        }
    }

    Timing timing() {
        Timing t;
        meta([&](std::string_view, const std::string& name) {
            if (name == "offset") t.offset = number();
            else if (name == "scale") t.scale = number();
            else return false;
            return true;
        });
        if (!std::isfinite(t.offset)) t.offset = 0;
        if (!std::isfinite(t.scale)) t.scale = 1;
        return t;
    }

    void readLayerMeta() {
        Layer& l = *layer_;
        meta([&](std::string_view, const std::string& name) {
            if (name == "defaultPrim") l.defaultPrim = textValue();
            else if (name == "upAxis") l.upAxis = textValue();
            else if (name == "metersPerUnit") l.metersPerUnit = numberValue();
            else if (name == "startTimeCode") l.firstCode = numberValue();
            else if (name == "endTimeCode") l.lastCode = numberValue();
            else if (name == "timeCodesPerSecond") l.codesPerSecond = numberValue();
            else if (name == "framesPerSecond") l.framesPerSecond = numberValue();
            else if (name == "relocates") l.root.relocates = true, ignoreValue();
            else if (name == "subLayers")
                list([&] {
                    Layer::Sub sub{asset(), {}};
                    if (peek() == '(') sub.timing = timing();
                    l.subLayers.push_back(std::move(sub));
                });
            else return false;
            return true;
        });
    }

    void readPrimMeta(PrimSpec& p, const std::string& where) {
        here_ = where;
        const auto paths = [&](ListEdit<std::string>& edit, std::string_view op) {
            auto& to = part(edit, op);
            list([&] { to.push_back(path(where)); });
        };
        const auto references = [&](ListEdit<Reference>& edit, std::string_view op) {
            auto& to = part(edit, op);
            list([&] {
                Reference r;
                if (peek() == '@') r.file = asset();
                if (peek() == '<') r.prim = path(where);
                else if (r.file.empty()) damaged();
                if (r.prim == "/") r.prim.clear();
                if (peek() == '(') r.timing = timing();
                to.push_back(std::move(r));
            });
        };
        meta([&](std::string_view op, const std::string& name) {
            if (name == "references") references(p.editArcs().references, op);
            else if (name == "payload") references(p.editArcs().payloads, op);
            else if (name == "inherits") paths(p.editArcs().inherits, op);
            else if (name == "specializes") paths(p.editArcs().specializes, op);
            else if (name == "variantSets") {
                auto& to = part(p.editArcs().variantSets, op);
                list([&] { to.push_back(string()); });
            } else if (name == "variants") {
                expect('{');
                while (!accept('}')) {
                    if (accept(';') || accept(',')) continue;
                    word();
                    const std::string set = name_();
                    expect('=');
                    p.editArcs().selection[set] = textValue();
                }
            } else if (name == "active") p.active = value({})->number(0) != 0;
            else if (name == "instanceable") p.instanceable = value({})->number(0) != 0;
            else if (name == "clips") p.clips = true, ignoreValue();
            else return false;
            return true;
        });
    }
    std::string name_() { return peek() == '"' || peek() == '\'' ? string() : std::string(word()); }

    // --- Objetos

    void readBody(PrimSpec& p, const std::string& where, int depth) {
        expect('{');
        while (!accept('}')) {
            if (accept(';')) continue;
            if (peek() == '\0') damaged();
            readPrimItem(p, where, depth);
        }
    }

    void readPrimItem(PrimSpec& p, const std::string& where, int depth) {
        if (depth > kMostDepth) throw CookError("El archivo USD tiene demasiados objetos unos dentro de otros");
        const auto w = peekWord();
        if (w == "def" || w == "over" || w == "class") {
            word();
            const std::string type = peek() == '"' || peek() == '\'' ? std::string() : std::string(word());
            const std::string name = string();
            if (name.empty() || name.find_first_of("/{}.") != std::string::npos) damaged();
            PrimSpec& child = p.child(name);
            child.kind = w == "def" ? PrimSpec::Kind::Def : w == "class" ? PrimSpec::Kind::Class : PrimSpec::Kind::Over;
            child.type = type == "__AnyType__" ? "" : type;
            const std::string path = (where == "/" ? "" : where) + "/" + name;
            if (peek() == '(') readPrimMeta(child, path);
            return readBody(child, path, depth + 1);
        }
        if (w == "variantSet") {
            word();
            auto& set = p.editArcs().variants[string()];
            expect('=');
            expect('{');
            while (!accept('}')) {
                if (accept(';')) continue;
                auto& variant = set[string()];
                if (!variant) variant = std::make_unique<PrimSpec>();
                if (peek() == '(') readPrimMeta(*variant, where);
                readBody(*variant, where, depth + 1);
            }
            return;
        }
        if (w == "reorder") {
            word();
            const auto what = word();
            if (what == "nameChildren" || what == "rootPrims") {
                expect('=');
                return list([&] { p.reorder.push_back(string()); });
            }
            if (what == "properties") {
                expect('=');
                return ignoreValue();
            }
            return readProperty(p, where, "reorder", what);
        }
        const auto op = listOp();
        readProperty(p, where, op, word());
    }

    void readProperty(PrimSpec& p, const std::string& where, std::string_view op, std::string_view w) {
        here_ = where;
        while (w == "custom" || w == "uniform" || w == "varying" || w == "config") w = word();
        std::string type(w);
        if (accept('[')) {
            expect(']');
            type += "[]";
        }
        const std::string name(word());
        Property& a = p.properties[name];
        a.type = type;
        a.link = type == "rel";
        std::string_view field;
        if (at_ < text_.size() && text_[at_] == '.') {
            ++at_;
            field = word();
        }
        const Shape shape = shapeOf(type);
        if (field == "timeSamples") {
            expect('=');
            a.samples = std::make_shared<std::vector<Sample>>();
            if (acceptWord("None")) return;
            expect('{');
            while (!accept('}')) {
                const double time = number();
                expect(':');
                a.samples->push_back({time, {value(shape), 0}});
                if (!accept(',') && peek() != '}') damaged();
            }
            if (std::any_of(a.samples->begin(), a.samples->end(), [](const Sample& s) { return !std::isfinite(s.time); })) damaged();
            std::stable_sort(a.samples->begin(), a.samples->end(), [](const Sample& x, const Sample& y) { return x.time < y.time; });
            return;
        }
        if (field == "spline") {
            expect('=');
            a.spline = true;
            return ignoreValue();
        }
        if (field == "connect" || a.link) {
            if (accept('=')) {
                auto& to = part(a.editTargets(), op);
                list([&] { to.push_back(path(where)); });
            }
        } else if (accept('=')) {
            if (type == "dictionary") ignoreValue();
            else a.value = {value(shape), 0};
        }
        if (peek() == '(')
            meta([&](std::string_view, const std::string& key) {
                if (key == "interpolation") a.interpolation = textValue();
                else if (key == "colorSpace") a.colorSpace = textValue();
                else if (key == "elementSize") a.elementSize = int(std::clamp(numberValue().value_or(0), 0., 1e6));
                else if (key == "bindMaterialAs") a.stronger = textValue() == "strongerThanDescendants";
                else if (key == "weight") a.weight = numberValue().value_or(0);
                else return false;
                return true;
            });
    }

    std::string_view text_;
    size_t at_ = 0;
    std::string here_ = "/";
    std::shared_ptr<Layer> layer_;
};

}  // namespace

std::shared_ptr<Layer> readText(std::string_view bytes) { return TextReader(bytes).read(); }

}  // namespace ff::formats::usd
