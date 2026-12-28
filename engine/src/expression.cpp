#include "expression.h"

#include "ff/mesh_ops.h"
#include "ff/nearest.h"
#include "noise.h"
#include "parallel.h"
#include "random.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <cmath>
#include <optional>

namespace ff {
namespace expression {
namespace {

constexpr int kMaxNesting = 200;
constexpr int kMaxHeight = 1500;  ///< De una expresión: 1+1+1+… se calcula de forma recursiva.
constexpr int kMaxLoops = 1'000'000;

[[noreturn]] void fail(int line, const std::string& what) {
    throw CookError("Línea " + std::to_string(line) + ": " + what);
}

// --- Datos que ve el código -------------------------------------------------

/// Columna de atributos ya localizada. Se lee la editable si el código la cambia.
struct Column {
    std::string name;
    char type = 'f';  ///< f, v o i.
    bool written = false;
    const float* f = nullptr;
    const Vec3* v = nullptr;
    const int32_t* i = nullptr;
    float* wf = nullptr;
    Vec3* wv = nullptr;
    int32_t* wi = nullptr;
};

struct Env {
    const std::vector<Column>* columns = nullptr;
    std::vector<Vec3d> vars;
    size_t element = 0;
    bool removed = false;
    int loops = 0;
    const CookContext* context = nullptr;
    unsigned work = 0, patience = 256;  ///< Órdenes hechas, y cada cuántas se mira si hay que parar.

    /// Se cuenta todo el trabajo, no el de cada elemento: muchos bucles cortos también tardan.
    void tick() {
        if (++work % patience == 0) context->checkCancelled();
    }
};

double finite(double x) { return std::isfinite(x) ? x : 0; }
float toFloat(double x) {
    const auto f = float(x);
    return std::isfinite(f) ? f : 0;
}
int32_t toInt(double x) { return int32_t(std::clamp(std::nearbyint(finite(x)), -2147483648.0, 2147483647.0)); }

// --- Árbol del programa -----------------------------------------------------

struct Expr {
    bool isVec = false;
    int height = 1;
    virtual ~Expr() = default;
    virtual double num(Env&) const = 0;
    virtual Vec3d vec(Env& e) const { return Vec3d::Constant(num(e)); }
};
using ExprPtr = std::unique_ptr<Expr>;

template <class Fn>
struct NumExpr final : Expr {
    Fn fn;
    explicit NumExpr(Fn f) : fn(std::move(f)) {}
    double num(Env& e) const override { return fn(e); }
};
template <class Fn>
struct VecExpr final : Expr {
    Fn fn;
    explicit VecExpr(Fn f) : fn(std::move(f)) { isVec = true; }
    double num(Env& e) const override { return fn(e).x(); }
    Vec3d vec(Env& e) const override { return fn(e); }
};
template <class Fn>
ExprPtr number(Fn fn) { return std::make_unique<NumExpr<Fn>>(std::move(fn)); }
template <class Fn>
ExprPtr vector(Fn fn) { return std::make_unique<VecExpr<Fn>>(std::move(fn)); }

enum class Flow { Next, Break, Continue, Done };
struct Stmt {
    virtual ~Stmt() = default;
    virtual Flow run(Env&) const = 0;
};
using StmtPtr = std::unique_ptr<Stmt>;

template <class Fn>
struct FnStmt final : Stmt {
    Fn fn;
    explicit FnStmt(Fn f) : fn(std::move(f)) {}
    Flow run(Env& e) const override {
        e.tick();
        return fn(e);
    }
};
template <class Fn>
StmtPtr statement(Fn fn) { return std::make_unique<FnStmt<Fn>>(std::move(fn)); }

struct Program {
    std::vector<StmtPtr> body;
    ExprPtr condition;
    std::vector<Column> columns;
    size_t variables = 0, length = 0;  ///< Cuántas variables, y cuántas piezas tiene el código.
    // Datos auxiliares, que solo se calculan si el código los usa.
    std::vector<Vec3> centers, normals;
    std::map<size_t, std::unique_ptr<Nearest>> nearest;
};

// --- Texto a piezas ---------------------------------------------------------

struct Token {
    enum Kind { End, Number, Name, Attribute, String, Symbol } kind = End;
    std::string text;
    double value = 0;
    char prefix = 0;  ///< Tipo pedido para un atributo: f@, v@ o i@.
    int line = 1;
};

bool isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (static_cast<unsigned char>(c) >= 0x80); }
bool isDigit(char c) { return c >= '0' && c <= '9'; }

std::vector<Token> tokenize(const std::string& s) {
    std::vector<Token> out;
    int line = 1;
    size_t i = 0;
    const auto word = [&] {
        const size_t start = i;
        while (i < s.size() && (isLetter(s[i]) || isDigit(s[i]))) ++i;
        return s.substr(start, i - start);
    };
    while (i < s.size()) {
        const char c = s[i];
        if (c == '\n') ++line;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++i;
            continue;
        }
        if (s.compare(i, 2, "//") == 0) {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (s.compare(i, 2, "/*") == 0) {
            const int start = line;
            for (i += 2; s.compare(i, 2, "*/") != 0; ++i) {
                if (i >= s.size()) fail(start, "falta cerrar el comentario con */");
                if (s[i] == '\n') ++line;
            }
            i += 2;
            continue;
        }
        Token t;
        t.line = line;
        if (isDigit(c) || (c == '.' && i + 1 < s.size() && isDigit(s[i + 1]))) {
            t.kind = Token::Number;
            const auto r = std::from_chars(s.data() + i, s.data() + s.size(), t.value);
            if (r.ec != std::errc{}) fail(line, "ese número es demasiado grande o pequeño");
            i = size_t(r.ptr - s.data());
        } else if (c == '@' || ((c == 'f' || c == 'v' || c == 'i') && i + 1 < s.size() && s[i + 1] == '@')) {
            t.kind = Token::Attribute;
            if (c != '@') t.prefix = c, ++i;
            ++i;
            t.text = word();
            if (t.text.empty() || isDigit(t.text[0])) fail(line, "falta el nombre del atributo después de @");
        } else if (isLetter(c)) {
            t.kind = Token::Name;
            t.text = word();
        } else if (c == '"' || c == '\'') {
            t.kind = Token::String;
            const size_t end = s.find(c, i + 1);
            if (end == std::string::npos || s.find('\n', i) < end) fail(line, "falta cerrar las comillas");
            t.text = s.substr(i + 1, end - i - 1);
            i = end + 1;
        } else {
            t.kind = Token::Symbol;
            for (const char* two : {"**", "==", "!=", "<=", ">=", "&&", "||", "+=", "-=", "*=", "/=", "++", "--"})
                if (s.compare(i, 2, two) == 0) t.text = two;
            if (t.text.empty()) {
                if (!std::strchr("+-*/%<>!=?:;,.(){}", c)) fail(line, std::string("no se esperaba «") + c + "»");
                t.text = c;
            }
            i += t.text.size();
        }
        out.push_back(std::move(t));
    }
    Token end;
    end.line = line;
    out.push_back(end);
    return out;
}

// --- Piezas a programa ------------------------------------------------------

class Compiler {
public:
    Compiler(CookContext& c, Geometry& g, Over over, const std::map<std::string, double>& constants, Program& program)
        : context_(c), geometry_(g), over_(over), constants_(constants), out_(program) {}

    void program(const std::string& code) {
        tokens_ = tokenize(code);
        while (peek().kind != Token::End) out_.body.push_back(parseStatement());
        finish();
    }
    void condition(const std::string& code) {
        tokens_ = tokenize(code);
        out_.condition = expression();
        accept(";");
        if (peek().kind != Token::End) unexpected();
        finish();
    }

private:
    AttributeTable& table() { return over_ == Over::Points ? geometry_.points : geometry_.prims; }

    void finish() {
        out_.variables = variables_.size();
        out_.length = tokens_.size();
        if (std::count_if(out_.columns.begin(), out_.columns.end(), [](const Column& c) { return c.written; }) > 100)
            throw CookError("El código cambia demasiados atributos. El máximo es 100");
        // Las columnas se piden al final: crear una puede mover las demás.
        for (Column& c : out_.columns)
            if (c.written) {
                context_.checkCancelled();
                const AttributeData* old = table().data(c.name);
                const size_t same = c.type == 'f' ? 0 : c.type == 'v' ? 1 : 2;
                if (old && old->index() != same) {
                    // El código pide otro tipo: se conservan los valores.
                    const AttributeData copy = *old;
                    const auto from = [&](size_t i) -> Vec3d {
                        if (const auto* f = std::get_if<std::vector<float>>(&copy)) return Vec3d::Constant((*f)[i]);
                        if (const auto* v = std::get_if<std::vector<Vec3>>(&copy)) return (*v)[i].cast<double>();
                        return Vec3d::Constant(std::get<std::vector<int32_t>>(copy)[i]);
                    };
                    for (size_t i = 0; i < table().size(); ++i) {
                        if (c.type == 'f') table().edit<float>(c.name)[i] = toFloat(from(i).x());
                        if (c.type == 'v') table().edit<Vec3>(c.name)[i] = from(i).cast<float>();
                        if (c.type == 'i') table().edit<int32_t>(c.name)[i] = toInt(from(i).x());
                    }
                }
                if (c.type == 'f') c.f = c.wf = table().edit<float>(c.name).data();
                if (c.type == 'v') c.v = c.wv = table().edit<Vec3>(c.name).data();
                if (c.type == 'i') c.i = c.wi = table().edit<int32_t>(c.name).data();
            }
        for (Column& c : out_.columns)
            if (!c.written) {
                if (c.type == 'f') c.f = table().find<float>(c.name)->data();
                if (c.type == 'v') c.v = table().find<Vec3>(c.name)->data();
                if (c.type == 'i') c.i = table().find<int32_t>(c.name)->data();
            }
    }

    // Lectura de piezas
    const Token& peek(size_t ahead = 0) const { return tokens_[std::min(at_ + ahead, tokens_.size() - 1)]; }
    Token next() {
        Token t = peek();
        if (at_ + 1 < tokens_.size()) ++at_;
        return t;
    }
    bool is(const char* symbol) const { return peek().kind == Token::Symbol && peek().text == symbol; }
    bool isWord(const char* word) const { return peek().kind == Token::Name && peek().text == word; }
    bool accept(const char* symbol) {
        if (!is(symbol)) return false;
        next();
        return true;
    }
    [[noreturn]] void unexpected() const {
        const Token& t = peek();
        if (t.kind == Token::End) fail(t.line, "el código termina antes de tiempo");
        fail(t.line, "no se esperaba «" + (t.kind == Token::Number ? std::string("un número") : t.text) + "»");
    }
    void expect(const char* symbol) {
        if (accept(symbol)) return;
        // Si falta el final de una línea, el fallo está en la anterior.
        const int line = at_ > 0 ? tokens_[at_ - 1].line : 1;
        fail(line, std::string("falta «") + symbol + "»");
    }

    struct Nest {
        Compiler& c;
        explicit Nest(Compiler& owner) : c(owner) {
            if (++c.depth_ > kMaxNesting) fail(c.peek().line, "hay demasiadas partes unas dentro de otras");
        }
        ~Nest() { --c.depth_; }
    };

    // Expresiones
    ExprPtr grown(ExprPtr e, std::initializer_list<int> children) {
        for (int h : children) e->height = std::max(e->height, h + 1);
        if (e->height > kMaxHeight) fail(peek().line, "la expresión es demasiado larga");
        return e;
    }

    /// Operación por componentes: con dos números da un número y, si no, un vector.
    template <class Op>
    ExprPtr both(ExprPtr a, ExprPtr b, Op op) {
        const int ha = a->height, hb = b->height;
        if (!a->isVec && !b->isVec)
            return grown(number([a = std::move(a), b = std::move(b), op](Env& e) {
                const double x = a->num(e);
                return double(op(x, b->num(e)));
            }), {ha, hb});
        return grown(vector([a = std::move(a), b = std::move(b), op](Env& e) {
            const Vec3d x = a->vec(e), y = b->vec(e);
            return Vec3d(op(x.x(), y.x()), op(x.y(), y.y()), op(x.z(), y.z()));
        }), {ha, hb});
    }
    template <class Op>
    ExprPtr single(ExprPtr a, Op op) {
        const int h = a->height;
        if (!a->isVec) return grown(number([a = std::move(a), op](Env& e) { return double(op(a->num(e))); }), {h});
        return grown(vector([a = std::move(a), op](Env& e) {
            const Vec3d x = a->vec(e);
            return Vec3d(op(x.x()), op(x.y()), op(x.z()));
        }), {h});
    }
    ExprPtr arithmetic(const std::string& op, ExprPtr a, ExprPtr b) {
        if (op == "+") return both(std::move(a), std::move(b), [](double x, double y) { return x + y; });
        if (op == "-") return both(std::move(a), std::move(b), [](double x, double y) { return x - y; });
        if (op == "*") return both(std::move(a), std::move(b), [](double x, double y) { return x * y; });
        if (op == "/") return both(std::move(a), std::move(b), [](double x, double y) { return y == 0 ? 0 : x / y; });
        if (op == "%")
            return both(std::move(a), std::move(b), [](double x, double y) { return y == 0 ? 0 : x - y * std::floor(x / y); });
        return both(std::move(a), std::move(b), [](double x, double y) { return std::pow(x, y); });
    }
    void wantNumber(const ExprPtr& e, int line) const {
        if (e->isVec) fail(line, "aquí hace falta un número y hay un vector; elige .x, .y o .z, o usa length()");
    }

    ExprPtr expression() {
        const Nest nest(*this);
        const int line = peek().line;
        ExprPtr test = orLevel();
        if (!accept("?")) return test;
        wantNumber(test, line);
        ExprPtr yes = expression();
        expect(":");
        ExprPtr no = expression();
        const std::initializer_list<int> heights{test->height, yes->height, no->height};
        if (yes->isVec || no->isVec)
            return grown(vector([t = std::move(test), y = std::move(yes), n = std::move(no)](Env& e) {
                return t->num(e) != 0 ? y->vec(e) : n->vec(e);
            }), heights);
        return grown(number([t = std::move(test), y = std::move(yes), n = std::move(no)](Env& e) {
            return t->num(e) != 0 ? y->num(e) : n->num(e);
        }), heights);
    }
    ExprPtr orLevel() {
        ExprPtr a = andLevel();
        while (is("||")) {
            const int line = next().line;
            ExprPtr b = andLevel();
            wantNumber(a, line);
            wantNumber(b, line);
            const int ha = a->height, hb = b->height;
            a = grown(number([a = std::move(a), b = std::move(b)](Env& e) { return double(a->num(e) != 0 || b->num(e) != 0); }), {ha, hb});
        }
        return a;
    }
    ExprPtr andLevel() {
        ExprPtr a = compare();
        while (is("&&")) {
            const int line = next().line;
            ExprPtr b = compare();
            wantNumber(a, line);
            wantNumber(b, line);
            const int ha = a->height, hb = b->height;
            a = grown(number([a = std::move(a), b = std::move(b)](Env& e) { return double(a->num(e) != 0 && b->num(e) != 0); }), {ha, hb});
        }
        return a;
    }
    ExprPtr compare() {
        ExprPtr a = sum();
        while (is("==") || is("!=") || is("<") || is(">") || is("<=") || is(">=")) {
            const Token op = next();
            ExprPtr b = sum();
            const int ha = a->height, hb = b->height;
            if (op.text == "==" || op.text == "!=") {
                const bool equal = op.text == "==";
                a = grown(number([a = std::move(a), b = std::move(b), equal](Env& e) { return double((a->vec(e) == b->vec(e)) == equal); }), {ha, hb});
                continue;
            }
            wantNumber(a, op.line);
            wantNumber(b, op.line);
            if (op.text == "<") a = both(std::move(a), std::move(b), [](double x, double y) { return x < y; });
            else if (op.text == ">") a = both(std::move(a), std::move(b), [](double x, double y) { return x > y; });
            else if (op.text == "<=") a = both(std::move(a), std::move(b), [](double x, double y) { return x <= y; });
            else a = both(std::move(a), std::move(b), [](double x, double y) { return x >= y; });
        }
        return a;
    }
    ExprPtr sum() {
        ExprPtr a = product();
        while (is("+") || is("-")) {
            const std::string op = next().text;
            a = arithmetic(op, std::move(a), product());
        }
        return a;
    }
    ExprPtr product() {
        ExprPtr a = unary();
        while (is("*") || is("/") || is("%")) {
            const std::string op = next().text;
            a = arithmetic(op, std::move(a), unary());
        }
        return a;
    }
    ExprPtr unary() {
        const Nest nest(*this);
        if (accept("-")) return single(unary(), [](double x) { return -x; });
        if (accept("+")) return unary();
        if (is("!")) {
            const int line = next().line;
            ExprPtr a = unary();
            wantNumber(a, line);
            return single(std::move(a), [](double x) { return x == 0; });
        }
        ExprPtr base = postfix();
        if (accept("**")) return arithmetic("**", std::move(base), unary());
        return base;
    }
    static std::optional<int> component(const std::string& name) {
        if (name == "x" || name == "r") return 0;
        if (name == "y" || name == "g") return 1;
        if (name == "z" || name == "b") return 2;
        return std::nullopt;
    }
    int componentName() {
        const Token t = next();
        const auto k = t.kind == Token::Name ? component(t.text) : std::nullopt;
        if (!k) fail(t.line, "«." + t.text + "» no es una parte de un vector; usa .x, .y o .z");
        return *k;
    }
    ExprPtr postfix() {
        ExprPtr a = primary();
        while (is(".")) {
            const int line = next().line;
            const int k = componentName();
            if (!a->isVec) fail(line, "un número no tiene .x, .y ni .z");
            const int h = a->height;
            a = grown(number([a = std::move(a), k](Env& e) { return a->vec(e)[k]; }), {h});
        }
        return a;
    }
    ExprPtr primary() {
        const Token t = next();
        if (t.kind == Token::Number) return number([v = t.value](Env&) { return v; });
        if (t.kind == Token::Attribute) return readAttribute(t);
        if (t.kind == Token::Name) {
            if (is("(")) return call(t);
            if (const auto v = variables_.find(t.text); v != variables_.end()) return readVariable(v->second);
            if (const auto c = constants_.find(t.text); c != constants_.end()) return number([v = c->second](Env&) { return v; });
            if (t.text == "pi") return number([](Env&) { return kPi; });
            fail(t.line, "«" + t.text + "» no existe todavía; dale antes un valor, o escribe @" + t.text + " si es un atributo");
        }
        if (t.kind == Token::Symbol && t.text == "(") {
            ExprPtr e = expression();
            expect(")");
            return e;
        }
        if (t.kind == Token::Symbol && t.text == "{") {
            ExprPtr parts[3];
            for (int k = 0; k < 3; ++k) {
                if (k) expect(",");
                const int line = peek().line;
                parts[k] = expression();
                wantNumber(parts[k], line);
            }
            expect("}");
            return makeVector(std::move(parts[0]), std::move(parts[1]), std::move(parts[2]));
        }
        if (at_ > 0 && t.kind != Token::End) --at_;
        unexpected();
    }
    ExprPtr makeVector(ExprPtr x, ExprPtr y, ExprPtr z) {
        const std::initializer_list<int> heights{x->height, y->height, z->height};
        return grown(vector([x = std::move(x), y = std::move(y), z = std::move(z)](Env& e) {
            const double a = x->num(e), b = y->num(e);
            return Vec3d(a, b, z->num(e));
        }), heights);
    }

    // Variables y atributos
    struct Variable {
        size_t slot;
        bool isVec;
    };
    ExprPtr readVariable(const Variable& v) {
        if (v.isVec) return vector([s = v.slot](Env& e) { return e.vars[s]; });
        return number([s = v.slot](Env& e) { return e.vars[s].x(); });
    }

    static char typeOf(const AttributeData& d) { return d.index() == 0 ? 'f' : d.index() == 1 ? 'v' : 'i'; }
    static char knownType(const std::string& name) {
        if (name == attr::color || name == attr::velocity) return 'v';
        if (name == attr::piece || name == attr::inside || name == "material") return 'i';
        if (name == attr::size || name == attr::age) return 'f';
        return 0;
    }
    static bool isComputed(const std::string& n) {
        return n == "N" || n == "ptnum" || n == "primnum" || n == "numpt" || n == "numprim" || n == "Frame" || n == "Time";
    }
    size_t column(const std::string& name, char type) {
        for (size_t i = 0; i < out_.columns.size(); ++i)
            if (out_.columns[i].name == name) {
                return i;
            }
        Column c;
        c.name = name;
        c.type = type;
        out_.columns.push_back(c);
        return out_.columns.size() - 1;
    }

    ExprPtr readAttribute(const Token& t) {
        const std::string& n = t.text;
        const bool prims = over_ == Over::Prims;
        if (n == "Frame") return number([](Env& e) { return double(e.context->frame()); });
        if (n == "Time") return number([](Env& e) { return e.context->seconds(); });
        if (n == "numpt") return number([v = double(geometry_.pointCount())](Env&) { return v; });
        if (n == "numprim") return number([v = double(geometry_.primCount())](Env&) { return v; });
        if (n == (prims ? "primnum" : "ptnum")) return number([](Env& e) { return double(e.element); });
        if (n == "ptnum" || n == "primnum")
            fail(t.line, "@" + n + " solo existe al recorrer " + (prims ? "puntos" : "caras"));
        if (n == "N") {
            if (out_.normals.empty()) computeNormals();
            return vector([all = &out_.normals](Env& e) -> Vec3d { return (*all)[e.element].cast<double>(); });
        }
        if (n == "P" && prims) {
            if (out_.centers.empty()) computeCenters();
            return vector([all = &out_.centers](Env& e) -> Vec3d { return (*all)[e.element].cast<double>(); });
        }
        const AttributeData* data = table().data(n);
        const auto known = std::find_if(out_.columns.begin(), out_.columns.end(), [&](const Column& c) { return c.name == n; });
        if (!data && known == out_.columns.end())
            fail(t.line, "no hay ningún atributo @" + n + " en " + (prims ? "las caras" : "los puntos"));
        const char type = known != out_.columns.end() ? known->type : typeOf(*data);
        const size_t k = column(n, type);
        if (type == 'v') return vector([k](Env& e) -> Vec3d { return (*e.columns)[k].v[e.element].cast<double>(); });
        if (type == 'i') return number([k](Env& e) { return double((*e.columns)[k].i[e.element]); });
        return number([k](Env& e) { return double((*e.columns)[k].f[e.element]); });
    }

    void computeNormals() {
        const Geometry& g = context_.input(0);
        if (over_ == Over::Points) {
            out_.normals = pointNormals(g);
            return;
        }
        out_.normals.assign(g.primCount(), Vec3::Zero());
        for (size_t i = 0; i < g.primCount(); ++i) {
            const auto p = g.prim(i);
            Vec3d sum = Vec3d::Zero();
            if (p.empty()) continue;
            const Vec3d o = g.positions()[size_t(p[0])].cast<double>();
            for (size_t k = 1; k + 1 < p.size(); ++k)
                sum += (g.positions()[size_t(p[k])].cast<double>() - o).cross(g.positions()[size_t(p[k + 1])].cast<double>() - o);
            out_.normals[i] = sum.normalized().cast<float>();
        }
    }
    void computeCenters() {
        const Geometry& g = context_.input(0);
        out_.centers.assign(g.primCount(), Vec3::Zero());
        for (size_t i = 0; i < g.primCount(); ++i) {
            const auto p = g.prim(i);
            for (int32_t v : p) out_.centers[i] += g.positions()[size_t(v)] / float(p.size());
        }
    }

    // Funciones
    const Geometry& geometryArgument(int line) {
        const Token t = next();
        if (t.kind != Token::Number || (t.value != 0 && t.value != 1)) fail(line, "el primer dato debe ser 0 o 1, el número de la entrada");
        source_ = size_t(t.value);
        if (!context_.hasInput(source_)) fail(line, "no hay nada conectado en la entrada " + std::to_string(source_ + 1));
        return context_.input(source_);
    }
    const Nearest* nearestIn(const Geometry& g) {
        auto& tree = out_.nearest[source_];
        if (!tree) tree = std::make_unique<Nearest>(g);
        return tree.get();
    }

    ExprPtr call(const Token& name) {
        const std::string& f = name.text;
        const int line = name.line;
        next();  // (
        if (f == "point" || f == "prim") {
            const Geometry& g = geometryArgument(line);
            const AttributeTable& from = f == "point" ? g.points : g.prims;
            expect(",");
            const Token which = next();
            if (which.kind != Token::String) fail(line, f + "() se usa así: " + f + "(1, \"P\", número)");
            const AttributeData* data = from.data(which.text);
            if (!data) fail(line, "esa entrada no tiene el atributo «" + which.text + "»");
            expect(",");
            ExprPtr index = expression();
            expect(")");
            wantNumber(index, line);
            const int h = index->height;
            auto row = [index = std::move(index)](Env& e, size_t count) {
                const double i = index->num(e);
                return i >= 0 && i < double(count) ? std::optional(size_t(i)) : std::nullopt;
            };
            if (const auto* v = std::get_if<std::vector<Vec3>>(data))
                return grown(vector([v, row = std::move(row)](Env& e) -> Vec3d {
                    const auto i = row(e, v->size());
                    return i ? Vec3d((*v)[*i].cast<double>()) : Vec3d(Vec3d::Zero());
                }), {h});
            if (const auto* v = std::get_if<std::vector<float>>(data))
                return grown(number([v, row = std::move(row)](Env& e) {
                    const auto i = row(e, v->size());
                    return i ? double((*v)[*i]) : 0.0;
                }), {h});
            const auto* v = std::get_if<std::vector<int32_t>>(data);
            return grown(number([v, row = std::move(row)](Env& e) {
                const auto i = row(e, v->size());
                return i ? double((*v)[*i]) : 0.0;
            }), {h});
        }
        if (f == "nearest" || f == "closest" || f == "npoints") {
            const Geometry& g = geometryArgument(line);
            if (f == "npoints") {
                expect(")");
                return number([n = double(g.pointCount())](Env&) { return n; });
            }
            expect(",");
            ExprPtr where = expression();
            expect(")");
            const int h = where->height;
            const Nearest* tree = nearestIn(g);
            if (f == "nearest")
                return grown(number([tree, w = std::move(where)](Env& e) { return double(tree->point(w->vec(e).cast<float>())); }), {h});
            if (g.primCount() == 0) fail(line, "closest() necesita una entrada con caras; para puntos usa nearest()");
            return grown(vector([tree, w = std::move(where)](Env& e) -> Vec3d { return tree->surface(w->vec(e).cast<float>()).position.cast<double>(); }), {h});
        }

        std::vector<ExprPtr> a;
        if (!accept(")")) {
            do a.push_back(expression());
            while (accept(","));
            expect(")");
        }
        const auto count = [&](size_t least, size_t most) {
            if (a.size() >= least && a.size() <= most) return;
            fail(line, f + "() necesita " + (least == most ? std::to_string(least) : "entre " + std::to_string(least) + " y " + std::to_string(most)) +
                           (most == 1 ? " dato" : " datos") + " y tiene " + std::to_string(a.size()));
        };
        const auto numbers = [&] { for (const auto& e : a) wantNumber(e, line); };
        int tallest = 0;
        for (const auto& e : a) tallest = std::max(tallest, e->height);

        using Unary = double (*)(double);
        static const std::map<std::string, Unary, std::less<>> unary = {
            {"sin", [](double x) { return std::sin(x); }},     {"cos", [](double x) { return std::cos(x); }},
            {"tan", [](double x) { return std::tan(x); }},     {"asin", [](double x) { return std::asin(std::clamp(x, -1.0, 1.0)); }},
            {"acos", [](double x) { return std::acos(std::clamp(x, -1.0, 1.0)); }},
            {"atan", [](double x) { return std::atan(x); }},   {"sqrt", [](double x) { return x > 0 ? std::sqrt(x) : 0; }},
            {"abs", [](double x) { return std::abs(x); }},     {"floor", [](double x) { return std::floor(x); }},
            {"ceil", [](double x) { return std::ceil(x); }},   {"round", [](double x) { return std::round(x); }},
            {"frac", [](double x) { return x - std::floor(x); }}, {"exp", [](double x) { return std::exp(x); }},
            {"log", [](double x) { return std::log(x); }},     {"sign", [](double x) { return double((x > 0) - (x < 0)); }},
            {"radians", [](double x) { return x * kPi / 180; }}, {"degrees", [](double x) { return x * 180 / kPi; }}};
        if (const auto u = unary.find(f); u != unary.end()) {
            count(1, 1);
            return single(std::move(a[0]), u->second);
        }
        if (f == "min" || f == "max") {
            count(2, 16);
            ExprPtr r = std::move(a[0]);
            for (size_t i = 1; i < a.size(); ++i)
                r = f == "min" ? both(std::move(r), std::move(a[i]), [](double x, double y) { return std::min(x, y); })
                               : both(std::move(r), std::move(a[i]), [](double x, double y) { return std::max(x, y); });
            return r;
        }
        if (f == "pow") return count(2, 2), arithmetic("**", std::move(a[0]), std::move(a[1]));
        if (f == "atan2") return count(2, 2), both(std::move(a[0]), std::move(a[1]), [](double y, double x) { return std::atan2(y, x); });
        if (f == "clamp" || f == "lerp" || f == "smoothstep") {
            count(3, 3);
            const char kind = f[0];
            const auto one = [kind](double x, double y, double z) {
                if (kind == 'c') return std::max(y, std::min(z, x));
                if (kind == 'l') return x + (y - x) * z;
                const double t = y == x ? double(z >= x) : std::clamp((z - x) / (y - x), 0.0, 1.0);
                return t * t * (3 - 2 * t);
            };
            const bool isVec = a[0]->isVec || a[1]->isVec || a[2]->isVec;
            if (!isVec)
                return grown(number([one, a = std::move(a)](Env& e) {
                    const double x = a[0]->num(e), y = a[1]->num(e);
                    return one(x, y, a[2]->num(e));
                }), {tallest});
            return grown(vector([one, a = std::move(a)](Env& e) {
                const Vec3d x = a[0]->vec(e), y = a[1]->vec(e), z = a[2]->vec(e);
                return Vec3d(one(x.x(), y.x(), z.x()), one(x.y(), y.y(), z.y()), one(x.z(), y.z(), z.z()));
            }), {tallest});
        }
        if (f == "fit") {
            count(5, 5);
            numbers();
            return grown(number([a = std::move(a)](Env& e) {
                const double x = a[0]->num(e), lo = a[1]->num(e), hi = a[2]->num(e), to = a[3]->num(e), end = a[4]->num(e);
                return lo == hi ? to : to + (end - to) * std::clamp((x - lo) / (hi - lo), 0.0, 1.0);
            }), {tallest});
        }
        if (f == "rand" || f == "randvec") {
            count(1, 2);
            auto dice = [a = std::move(a)](Env& e) {
                Hasher h;
                for (const auto& x : a) {
                    const Vec3d v = x->vec(e);
                    // Se suma 0 para que -0 y 0 den lo mismo.
                    for (int k = 0; k < (x->isVec ? 3 : 1); ++k) h.add(v[k] + 0.0);
                }
                return Random(h.value());
            };
            if (f == "rand") return grown(number([dice = std::move(dice)](Env& e) { return dice(e).unit(); }), {tallest});
            return grown(vector([dice = std::move(dice)](Env& e) {
                Random r = dice(e);
                const double x = r.unit(), y = r.unit();
                return Vec3d(x, y, r.unit());
            }), {tallest});
        }
        if (f == "noise" || f == "vnoise") {
            count(1, 2);
            if (a.size() == 2) wantNumber(a[1], line);
            auto sample = [a = std::move(a)](Env& e, uint64_t seed) {
                const Vec3d at = a[0]->vec(e);
                if (!(at.cwiseAbs().maxCoeff() < 1e9)) return 0.0;
                return fractalNoise(at, a.size() == 2 ? std::clamp(toInt(a[1]->num(e)), 1, 12) : 1, seed);
            };
            if (f == "noise") return grown(number([sample = std::move(sample)](Env& e) { return sample(e, 0); }), {tallest});
            return grown(vector([sample = std::move(sample)](Env& e) { return Vec3d(sample(e, 1), sample(e, 2), sample(e, 3)); }), {tallest});
        }
        if (f == "length") {
            count(1, 1);
            if (!a[0]->isVec) return single(std::move(a[0]), [](double x) { return std::abs(x); });
            return grown(number([a = std::move(a)](Env& e) { return a[0]->vec(e).norm(); }), {tallest});
        }
        if (f == "normalize") {
            count(1, 1);
            return grown(vector([a = std::move(a)](Env& e) -> Vec3d {
                const Vec3d v = a[0]->vec(e);
                const double n = v.norm();
                return n > 0 ? Vec3d(v / n) : Vec3d(Vec3d::Zero());
            }), {tallest});
        }
        if (f == "dot") return count(2, 2), grown(number([a = std::move(a)](Env& e) { return a[0]->vec(e).dot(a[1]->vec(e)); }), {tallest});
        if (f == "distance") return count(2, 2), grown(number([a = std::move(a)](Env& e) { return (a[0]->vec(e) - a[1]->vec(e)).norm(); }), {tallest});
        if (f == "cross") return count(2, 2), grown(vector([a = std::move(a)](Env& e) -> Vec3d { return a[0]->vec(e).cross(a[1]->vec(e)); }), {tallest});
        if (f == "rotate") {
            count(3, 3);
            wantNumber(a[2], line);
            return grown(vector([a = std::move(a)](Env& e) -> Vec3d {
                const Vec3d v = a[0]->vec(e), axis = a[1]->vec(e);
                const double n = axis.norm();
                return n > 0 ? Vec3d(Eigen::AngleAxisd(a[2]->num(e) * kPi / 180, axis / n) * v) : v;
            }), {tallest});
        }
        if (f == "vec") {
            if (a.size() != 1) count(3, 3);
            if (a.size() == 1) return grown(vector([a = std::move(a)](Env& e) { return a[0]->vec(e); }), {tallest});
            numbers();
            return makeVector(std::move(a[0]), std::move(a[1]), std::move(a[2]));
        }
        if (f == "remove") {
            count(0, 0);
            return number([](Env& e) { return e.removed = true, 0.0; });
        }
        fail(line, "la función «" + f + "» no existe");
    }

    // Órdenes
    StmtPtr block() {
        if (!accept("{")) return parseStatement();
        std::vector<StmtPtr> all;
        while (!accept("}")) {
            if (peek().kind == Token::End) fail(peek().line, "falta «}»");
            all.push_back(parseStatement());
        }
        return statement([all = std::move(all)](Env& e) {
            for (const auto& s : all)
                if (const Flow f = s->run(e); f != Flow::Next) return f;
            return Flow::Next;
        });
    }

    StmtPtr loop(ExprPtr test, StmtPtr step, StmtPtr body, int line) {
        return statement([test = std::move(test), step = std::move(step), body = std::move(body), line](Env& e) {
            while (!test || test->num(e) != 0) {
                e.tick();
                if (++e.loops > kMaxLoops) fail(line, "este bucle no acaba, o da más de un millón de vueltas");
                const Flow f = body->run(e);
                if (f == Flow::Break) break;
                if (f == Flow::Done) return f;
                if (step) step->run(e);
            }
            return Flow::Next;
        });
    }

    StmtPtr parseStatement() {
        const Nest nest(*this);
        const int line = peek().line;
        if (is("{")) return block();
        if (accept(";")) return statement([](Env&) { return Flow::Next; });
        if (isWord("if")) {
            next();
            expect("(");
            ExprPtr test = expression();
            wantNumber(test, line);
            expect(")");
            StmtPtr yes = block(), no;
            if (isWord("else")) next(), no = block();
            return statement([test = std::move(test), yes = std::move(yes), no = std::move(no)](Env& e) {
                if (test->num(e) != 0) return yes->run(e);
                return no ? no->run(e) : Flow::Next;
            });
        }
        if (isWord("while") || isWord("for")) {
            const bool isFor = next().text == "for";
            expect("(");
            StmtPtr first, step;
            ExprPtr test;
            if (isFor) {
                if (!is(";")) first = simple();
                expect(";");
            }
            if (!isFor || !is(";")) {
                test = expression();
                wantNumber(test, line);
            }
            if (isFor) {
                expect(";");
                if (!is(")")) step = simple();
            }
            expect(")");
            ++loopDepth_;
            StmtPtr body = block();
            --loopDepth_;
            StmtPtr repeat = loop(std::move(test), std::move(step), std::move(body), line);
            if (!first) return repeat;
            return statement([first = std::move(first), repeat = std::move(repeat)](Env& e) {
                first->run(e);
                return repeat->run(e);
            });
        }
        if (isWord("break") || isWord("continue") || isWord("return")) {
            const std::string word = next().text;
            if (word != "return" && loopDepth_ == 0) fail(line, "«" + word + "» solo sirve dentro de un bucle");
            expect(";");
            const Flow f = word == "break" ? Flow::Break : word == "continue" ? Flow::Continue : Flow::Done;
            return statement([f](Env&) { return f; });
        }
        StmtPtr s = simple();
        expect(";");
        return s;
    }

    /// Una asignación o una llamada, sin el punto y coma.
    StmtPtr simple() {
        const Token t = peek();
        const auto isAssign = [&](size_t k) {
            const Token& s = peek(k);
            if (s.kind != Token::Symbol) return false;
            for (const char* op : {"=", "+=", "-=", "*=", "/=", "++", "--"})
                if (s.text == op) return true;
            return false;
        };
        const bool part = peek(1).kind == Token::Symbol && peek(1).text == ".";
        if ((t.kind == Token::Name || t.kind == Token::Attribute) && (isAssign(1) || (part && isAssign(3)))) return assignment();
        // Se admite escribir el tipo delante, como en otros lenguajes.
        if (t.kind == Token::Name && (t.text == "float" || t.text == "int" || t.text == "vector") && peek(1).kind == Token::Name && isAssign(2)) {
            next();
            return assignment();
        }
        if (t.kind != Token::Name || peek(1).text != "(") {
            if (t.kind == Token::Name || t.kind == Token::Attribute) next();
            unexpected();
        }
        ExprPtr e = expression();
        return statement([e = std::move(e)](Env& env) {
            e->num(env);
            return Flow::Next;
        });
    }

    StmtPtr assignment() {
        const Token target = next();
        std::optional<int> part;
        if (accept(".")) part = componentName();
        const Token op = next();
        const bool attribute = target.kind == Token::Attribute;
        if (attribute && (isComputed(target.text) || (target.text == "P" && over_ == Over::Prims)))
            fail(target.line, "@" + target.text + " no se puede cambiar");
        if (!attribute && (constants_.contains(target.text) || target.text == "pi"))
            fail(target.line, "«" + target.text + "» no se puede cambiar; usa otro nombre");

        ExprPtr value;
        if (op.text != "=") {
            // a += b se calcula como a = a + b.
            ExprPtr old;
            if (attribute) old = readAttribute(target);
            else if (const auto v = variables_.find(target.text); v != variables_.end()) old = readVariable(v->second);
            else fail(target.line, "«" + target.text + "» no tiene todavía ningún valor");
            if (part) {
                if (!old->isVec) fail(target.line, "un número no tiene .x, .y ni .z");
                old = number([o = std::move(old), k = *part](Env& e) { return o->vec(e)[k]; });
            }
            ExprPtr by = op.text == "++" || op.text == "--" ? number([](Env&) { return 1.0; }) : expression();
            value = arithmetic(op.text.substr(0, 1), std::move(old), std::move(by));
        } else {
            value = expression();
        }
        if (part) wantNumber(value, target.line);

        if (!attribute) {
            auto v = variables_.find(target.text);
            if (v == variables_.end()) {
                if (part) fail(target.line, "«" + target.text + "» no tiene todavía ningún valor");
                v = variables_.emplace(target.text, Variable{variables_.size(), value->isVec}).first;
            }
            const Variable var = v->second;
            if (part && !var.isVec) fail(target.line, "un número no tiene .x, .y ni .z");
            if (!var.isVec) wantNumber(value, target.line);
            if (part)
                return statement([value = std::move(value), s = var.slot, k = *part](Env& e) {
                    const double x = value->num(e);
                    e.vars[s][k] = x;
                    return Flow::Next;
                });
            return statement([value = std::move(value), s = var.slot](Env& e) {
                const Vec3d x = value->vec(e);
                e.vars[s] = x;
                return Flow::Next;
            });
        }

        const std::string& n = target.text;
        const AttributeData* data = table().data(n);
        const auto old = std::find_if(out_.columns.begin(), out_.columns.end(), [&](const Column& c) { return c.name == n; });
        char type = old != out_.columns.end() ? old->type
                    : target.prefix           ? target.prefix
                    : data                    ? typeOf(*data)
                    : knownType(n)            ? knownType(n)
                                              : (value->isVec || part ? 'v' : 'f');
        if (n == "P") type = 'v';
        if (type != 'v') {
            if (part) fail(target.line, "@" + n + " es un número y no tiene .x, .y ni .z");
            wantNumber(value, target.line);
        }
        const size_t k = column(n, type);
        out_.columns[k].written = true;
        if (type == 'f')
            return statement([value = std::move(value), k](Env& e) {
                (*e.columns)[k].wf[e.element] = toFloat(value->num(e));
                return Flow::Next;
            });
        if (type == 'i')
            return statement([value = std::move(value), k](Env& e) {
                (*e.columns)[k].wi[e.element] = toInt(value->num(e));
                return Flow::Next;
            });
        return statement([value = std::move(value), k, part = part.value_or(-1)](Env& e) {
            const Vec3 x = value->vec(e).cast<float>();
            Vec3& to = (*e.columns)[k].wv[e.element];
            // Un valor imposible, como log(-1), deja el que había.
            for (int c = 0; c < 3; ++c)
                if ((part < 0 || part == c) && std::isfinite(x[c])) to[c] = x[c];
            return Flow::Next;
        });
    }

    CookContext& context_;
    Geometry& geometry_;
    Over over_;
    const std::map<std::string, double>& constants_;
    Program& out_;
    std::vector<Token> tokens_;
    size_t at_ = 0, source_ = 0;
    int depth_ = 0, loopDepth_ = 0;
    std::map<std::string, Variable> variables_;
};

/// fn(entorno, elemento) para todos, en paralelo y con un entorno por tarea.
template <class Fn>
void forEachElement(CookContext& c, const Program& program, size_t count, const Fn& fn) {
    constexpr size_t kBlock = 512;
    parallelFor((count + kBlock - 1) / kBlock, 1, [&](size_t block) {
        c.checkCancelled();
        Env e;
        e.columns = &program.columns;
        e.context = &c;
        // Una orden larga puede costar tanto como muchas cortas.
        e.patience = unsigned(std::clamp<size_t>(20000 / (program.length + 1), 1, 256));
        for (size_t i = block * kBlock; i < std::min(count, (block + 1) * kBlock); ++i) {
            e.vars.assign(program.variables, Vec3d::Zero());
            e.element = i;
            e.removed = false;
            e.loops = 0;
            e.tick();
            fn(e, i);
        }
    });
}

}  // namespace

Geometry run(CookContext& c, const std::string& code, Over over, const std::map<std::string, double>& constants) {
    Geometry g = c.input(0);
    const size_t count = over == Over::Points ? g.pointCount() : g.primCount();
    Program program;
    Compiler(c, g, over, constants, program).program(code);
    std::vector<uint8_t> removed(count, 0);
    forEachElement(c, program, count, [&](Env& e, size_t i) {
        for (const auto& s : program.body)
            if (s->run(e) != Flow::Next) break;
        removed[i] = e.removed;
    });
    if (std::find(removed.begin(), removed.end(), 1) == removed.end()) return g;
    return over == Over::Points ? withoutPoints(g, removed) : withoutPrims(g, removed, false);
}

std::vector<uint8_t> test(CookContext& c, const std::string& condition, Over over) {
    Geometry g = c.input(0);
    const size_t count = over == Over::Points ? g.pointCount() : g.primCount();
    Program program;
    Compiler(c, g, over, {}, program).condition(condition);
    std::vector<uint8_t> result(count, 0);
    forEachElement(c, program, count, [&](Env& e, size_t i) { result[i] = program.condition->num(e) != 0; });
    return result;
}

bool usesTime(const std::string& code) {
    return code.find("@Frame") != std::string::npos || code.find("@Time") != std::string::npos;
}

}  // namespace expression

Geometry withoutPrims(const Geometry& g, const std::vector<uint8_t>& removed, bool loosePoints) {
    std::vector<int32_t> starts{0}, vertices, rows;
    std::vector<uint8_t> used(g.pointCount(), 0), touched(g.pointCount(), 0);
    for (size_t i = 0; i < g.primCount(); ++i) {
        for (int32_t v : g.prim(i)) (removed[i] ? touched : used)[size_t(v)] = 1;
        if (removed[i]) continue;
        vertices.insert(vertices.end(), g.prim(i).begin(), g.prim(i).end());
        starts.push_back(int32_t(vertices.size()));
        rows.push_back(int32_t(i));
    }
    Geometry out = g;
    out.setTopology(starts, std::move(vertices));
    out.prims = g.prims.gather(rows);
    if (!loosePoints) return out;
    // Los puntos que ya estaban sueltos, como unas partículas, se quedan.
    for (size_t i = 0; i < used.size(); ++i) used[i] = touched[i] && !used[i];
    return withoutPoints(out, used);
}

Geometry withoutPoints(const Geometry& g, const std::vector<uint8_t>& removed) {
    std::vector<int32_t> index(g.pointCount(), -1), rows, starts{0}, vertices, primRows;
    for (size_t i = 0; i < removed.size(); ++i)
        if (!removed[i]) {
            index[i] = int32_t(rows.size());
            rows.push_back(int32_t(i));
        }
    for (size_t i = 0; i < g.primCount(); ++i) {
        const auto p = g.prim(i);
        if (std::any_of(p.begin(), p.end(), [&](int32_t v) { return index[size_t(v)] < 0; })) continue;
        for (int32_t v : p) vertices.push_back(index[size_t(v)]);
        starts.push_back(int32_t(vertices.size()));
        primRows.push_back(int32_t(i));
    }
    Geometry out;
    out.points = g.points.gather(rows);
    out.setTopology(std::move(starts), std::move(vertices));
    out.prims = g.prims.gather(primRows);
    out.detail = g.detail;
    out.volumes = g.volumes;
    return out;
}

}  // namespace ff
