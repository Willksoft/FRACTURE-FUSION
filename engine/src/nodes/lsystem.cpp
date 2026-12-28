#include "nodes/nodes.h"
#include "random.h"

#include <cmath>
#include <map>
#include <sstream>

namespace ff::nodes {
namespace {

constexpr size_t kMaxSymbols = 4'000'000;

/// Reglas de Lindenmayer: en cada vuelta, cada letra se sustituye por su texto.
/// Si una letra tiene varias reglas, se elige una al azar cada vez.
std::map<char, std::vector<std::string>> parseRules(const std::string& text) {
    std::map<char, std::vector<std::string>> rules;
    std::istringstream lines(text);
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number) {
        std::erase_if(line, [](char ch) { return ch == ' ' || ch == '\t' || ch == '\r'; });
        if (line.empty()) continue;
        if (line.size() < 2 || line[1] != '=') throw CookError("Línea " + std::to_string(number) + ": una regla se escribe así: F = FF[+F]");
        rules[line[0]].push_back(line.substr(2));
    }
    return rules;
}

Geometry grow(CookContext& c) {
    const auto rules = parseRules(c.getString("rules"));
    const auto seed = uint64_t(c.getInt("seed"));
    Random random(seed);
    std::string word;
    for (char ch : c.getString("axiom"))
        if (ch != ' ' && ch != '\n' && ch != '\r' && ch != '\t') word += ch;
    for (int i = 0; i < c.getInt("iterations"); ++i) {
        c.checkCancelled();
        std::string next;
        for (char ch : word) {
            const auto rule = rules.find(ch);
            if (rule == rules.end()) next += ch;
            else next += rule->second[size_t(random.unit() * double(rule->second.size()))];
            if (next.size() > kMaxSymbols) throw CookError("El árbol crece demasiado. Baja las vueltas");
        }
        word = std::move(next);
    }

    struct Turtle {
        Vec3d position = Vec3d::Zero();
        Eigen::Matrix3d frame = Eigen::Matrix3d::Identity();  // columnas: derecha, hacia delante y fuera
        double step = 1, width = 1;
        int32_t curve = -1;  ///< Rama que se está trazando.
    };
    const double angle = c.getFloat("angle") * kPi / 180, vary = c.getFloat("variation");
    const double shrink = c.getFloat("step_ratio"), thin = c.getFloat("width_ratio"), pull = c.getFloat("gravity");
    const bool leaves = c.getString("output") == "leaves";
    Turtle t;
    t.step = c.getFloat("step");
    t.width = c.getFloat("width");
    std::vector<Turtle> stack;
    std::vector<std::vector<std::pair<Vec3, float>>> branches;
    std::vector<Vec3> ends;
    const bool branched = word.find('[') != std::string::npos;
    for (size_t i = 0; i < word.size(); ++i) {
        if (i % 65536 == 0) c.checkCancelled();
        const auto turn = [&](double by, int axis) {
            by *= 1 + vary * (2 * random.unit() - 1);
            t.frame = t.frame * Eigen::AngleAxisd(by, Vec3d::Unit(axis)).toRotationMatrix();
        };
        switch (const char ch = word[i]) {
            case 'F':
            case 'G': {
                if (t.curve < 0) {
                    t.curve = int32_t(branches.size());
                    branches.push_back({{t.position.cast<float>(), float(t.width)}});
                }
                // Las ramas finas se doblan hacia abajo.
                if (pull != 0) {
                    const Vec3d ahead = t.frame.col(1), axis = ahead.cross(-Vec3d::UnitY());
                    if (axis.norm() > 1e-6) t.frame = Eigen::AngleAxisd(pull * 0.2 * axis.norm(), axis.normalized()).toRotationMatrix() * t.frame;
                }
                t.position += t.frame.col(1) * t.step * (1 + 0.5 * vary * (2 * random.unit() - 1));
                t.width *= 0.5 + 0.5 * thin;
                branches[size_t(t.curve)].emplace_back(t.position.cast<float>(), float(t.width));
                break;
            }
            case '+': turn(angle, 2); break;
            case '-': turn(-angle, 2); break;
            case '&': turn(angle, 0); break;
            case '^': turn(-angle, 0); break;
            case '/': turn(angle, 1); break;
            case '\\': turn(-angle, 1); break;
            case '|': turn(kPi, 2); break;
            case '!': t.width *= thin; break;
            case '"': t.step *= shrink; break;
            // Del tronco no salen hojas.
            case 'L':
                if (t.width <= 0.3 * c.getFloat("width") || !branched) ends.push_back(t.position.cast<float>());
                break;
            case '[':
                stack.push_back(t);
                t.curve = -1;
                break;
            case ']':
                if (stack.empty()) throw CookError("Hay un ] sin su [");
                t = stack.back();
                stack.pop_back();
                break;
            default: (void)ch; break;  // las demás letras solo sirven para las reglas
        }
    }
    const Vec3 center = c.getVec3("center");
    if (leaves) {
        for (Vec3& p : ends) p += center;
        Geometry g = Geometry::fromPoints(std::move(ends));
        auto& size = g.points.edit<float>(attr::size);
        for (size_t i = 0; i < size.size(); ++i) size[i] = float(c.getFloat("leaf") * (0.6 + 0.8 * Random(seed + 3, i).unit()));
        return g;
    }
    std::vector<Vec3> points;
    std::vector<float> size;
    std::vector<int32_t> id;
    for (size_t b = 0; b < branches.size(); ++b)
        for (const auto& [p, w] : branches[b]) {
            points.push_back(p + center);
            size.push_back(w);
            id.push_back(int32_t(b));
        }
    Geometry g = Geometry::fromPoints(std::move(points));
    g.points.edit<float>(attr::size) = std::move(size);
    g.points.edit<int32_t>(attr::curve) = std::move(id);
    return g;
}

}  // namespace

void registerLSystem(Registry& registry) {
    registry.add({.id = "lsystem", .label = "Árbol", .category = category::create,
                  .description = "Plantas que crecen con reglas (sistema de Lindenmayer). Las ramas van a Barrer; las hojas, a Copiar en puntos.",
                  .inputs = {},
                  .params = {ParamSpec::choice("output", "Devuelve", {{"branches", "Las ramas"}, {"leaves", "Las hojas"}}),
                             ParamSpec::integer("iterations", "Vueltas", 6, 0, 10).limits(0, 30),
                             ParamSpec::real("angle", "Ángulo (grados)", 28, 0, 90),
                             ParamSpec::real("step", "Tramo", 0.6, 0.01, 2).limits(1e-4, 1e4),
                             ParamSpec::real("step_ratio", "Acortar cada rama", 0.85, 0.3, 1).limits(0, 10),
                             ParamSpec::real("width", "Grosor del tronco", 0.35, 0.01, 1).limits(0, 1e3),
                             ParamSpec::real("width_ratio", "Afinar cada rama", 0.7, 0.3, 1).limits(0, 1),
                             ParamSpec::real("gravity", "Caída de las ramas", 0.1, -1, 1).limits(-10, 10),
                             ParamSpec::real("variation", "Variación", 0.35, 0, 1).limits(0, 1),
                             ParamSpec::real("leaf", "Tamaño de las hojas", 0.25, 0.01, 1).limits(0, 1e3),
                             ParamSpec::vector("center", "Posición", Vec3(0, 0, 0), -5, 5),
                             ParamSpec::text("axiom", "Principio", "FFA"),
                             ParamSpec::text("rules", "Reglas", "A = F!\"[&FLA]//[&FLA]///[&FLA]L\nA = F!\"[&FLA]///[&FLA]L\n")
                                 .tip("F avanza. + - giran, & ^ inclinan, / \\ ruedan, [ ] abren y cierran una rama, ! afina, \" acorta, L hoja."),
                             ParamSpec::integer("seed", "Semilla", 1, 0, 100).limits(0, 1e9)},
                  .cook = grow});
}

}  // namespace ff::nodes
