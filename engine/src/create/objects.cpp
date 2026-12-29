#include "ff/create.h"

#include "words.h"

#include <algorithm>
#include <array>
#include <utility>

namespace ff::create {
namespace {

using words::has;
using words::hasAny;

/// Receta para el nodo «Objeto por piezas». Entre llaves va el material de siempre;
/// si la descripción pide otro material u otro color, se cambia el primero.
struct Recipe {
    std::string_view name, others;  ///< Otros nombres, separados por espacios.
    std::string_view parts;
};

constexpr Recipe kRecipes[] = {
    {"taza", "tazon mug", "torno 0 0 0 0,03 0 0,038 0,004 0,041 0,05 0,041 0,092 0,041 0,092 0,037 0,092 0,037 0,092 0,036 0,05 0,033 0,01 0,001 0,008 {ceramica blanca}\n"
                          "tubo 0,0055 0,038 0,076 0 0,064 0,072 0 0,068 0,042 0 0,039 0,024 0 {ceramica blanca}\ncilindro 0 0,008 0 0,036 0,066 cafe rugoso 0,1\n"},
    {"plato", "", "torno 0 0 0 0,06 0 0,065 0,003 0,13 0,022 0,132 0,024 0,12 0,022 0,075 0,008 0,001 0,007 {ceramica blanca}\n"},
    {"vaso", "copa*", "torno 0 0 0 0,03 0 0,031 0 0,036 0,12 0,036 0,12 0,0345 0,12 0,0345 0,12 0,029 0,008 0,001 0,008 {vidrio}\ncilindro 0 0,009 0 0,0295 0,07 0,0325 agua\n"},
    {"botella", "", "torno 0 0 0 0,034 0 0,037 0,004 0,037 0,17 0,034 0,2 0,014 0,24 0,0135 0,29 0,015 0,3 0,015 0,3 0,001 0,3 {vidrio verde oscuro}\ncilindro 0 0,06 0 0,0375 0,08 papel crema\ncilindro 0 0,298 0 0,0125 0,018 madera claro\n"},
    {"jarron", "florero", "torno 0 0 0 0,05 0 0,055 0,005 0,1 0,12 0,075 0,24 0,045 0,3 0,058 0,33 0,055 0,33 0,04 0,3 0,06 0,24 0,001 0,2 {ceramica celeste}\n"
                          "tubo 0,002 0 0,2 0 0,02 0,4 0,01 0,07 0,52 0,02 hoja\ntubo 0,002 0 0,2 0 -0,02 0,4 0,01 -0,06 0,56 -0,03 hoja\ntubo 0,002 0 0,2 0 0 0,42 -0,02 0,01 0,6 -0,05 hoja\n"
                          "esfera 0,07 0,53 0,02 0,035 0,028 papel rosa\nesfera -0,06 0,57 -0,03 0,032 0,026 papel blanco\nesfera 0,01 0,61 -0,05 0,036 0,03 papel rojo\n"},
    {"libro", "cuaderno diario", "caja 0 0 0 0,15 0,003 0,22 {tela granate}\ncaja 0,002 0,003 0 0,143 0,022 0,212 papel crema redondo 0,001\ncaja 0 0,025 0 0,15 0,003 0,22 {tela granate}\ncaja -0,074 0 0 0,004 0,028 0,22 {tela granate}\n"},
    {"carta", "sobre papel nota", "caja 0 0 0 0,22 0,0012 0,11 {papel crema}\ncaja 0 0,0012 0,018 0,03 0,0008 0,03 cera rojo\n"},
    {"telefono", "movil celular", "caja 0 0 0 0,073 0,0075 0,15 {plastico negro} redondo 0,0035\ncaja 0 0,0072 0 0,067 0,0006 0,143 plastico azul oscuro brilla 0,6 rugoso 0,05 redondo 0,0002\n"},
    {"ordenador", "portatil computador* laptop", "caja 0 0 0 0,34 0,014 0,235 {metal gris} redondo 0,006\ncaja 0 0,0135 0,03 0,28 0,002 0,1 plastico negro\ncaja 0 0,012 -0,118 0,34 0,225 0,008 {metal gris} redondo 0,003 inclina -12\n"
                                                  "caja 0 0,02 -0,1135 0,322 0,2 0,002 plastico celeste brilla 0,7 rugoso 0,1 redondo 0,0005 inclina -12\n"},
    {"vela", "", "cilindro 0 0 0 0,055 0,008 laton redondo 0,003\ncilindro 0 0,008 0 0,028 0,13 {cera} redondo 0,006\ntubo 0,0012 0 0,136 0 0,001 0,15 0 plastico negro\ntorno 0 0,145 0 0,001 0 0,007 0,01 0,005 0,024 0,0005 0,042 papel naranja brilla 40\n"},
    {"farol", "farolillo linterna", "cilindro 0 0 0 0,075 0,02 {metal negro}\ncilindro 0 0,02 0 0,06 0,16 vidrio\ncilindro 0 0,02 0 0,02 0,07 cera\ntorno 0 0,088 0 0,001 0 0,008 0,012 0,0005 0,045 papel naranja brilla 60\n"
                                   "tubo 0,004 0,062 0,02 0 0,062 0,18 0 {metal negro} espejo\ncilindro 0 0,18 0 0,085 0,05 0,03 {metal negro}\ntubo 0,003 -0,05 0,21 0 0 0,3 0 0,05 0,21 0 {metal negro}\n"},
    {"farola", "", "cilindro 0 0 0 0,16 0,25 0,1 {metal negro} redondo 0,02\ncilindro 0 0,25 0 0,055 3,1 0,04 {metal negro}\ncilindro 0 3,3 0 0,1 0,06 0,17 {metal negro}\ncilindro 0 3,36 0 0,13 0,36 0,19 vidrio\nesfera 0 3,52 0 0,07 papel crema brilla 90\ncono 0 3,72 0 0,24 0,2 {metal negro}\n"},
    {"reloj", "", "cilindro 0 0,16 -0,02 0,16 0,035 {metal negro} inclina 90 redondo 0,008\ncilindro 0 0,16 0,0145 0,145 0,002 papel blanco inclina 90\ncaja 0 0,16 0,0175 0,008 0,085 0,002 plastico negro\ncaja 0 0,16 0,0175 0,006 0,11 0,002 plastico negro ladea -70\ncilindro 0 0,16 0,017 0,009 0,004 laton inclina 90\n"},
    {"maleta", "maletin", "caja 0 0,03 0 0,62 0,42 0,2 {cuero} redondo 0,035\ncaja 0 0,23 0 0,626 0,012 0,206 metal redondo 0,004\ntubo 0,012 -0,09 0,445 0 -0,075 0,49 0 0,075 0,49 0 0,09 0,445 0 cuero negro\ncaja 0,18 0,2 0,1 0,045 0,06 0,012 laton espejo\ncilindro 0,25 0 0,06 0,022 0,035 goma espejo\n"},
    {"cofre", "baul", "caja 0 0 0 0,9 0,42 0,5 {madera marron} redondo 0,01\ncilindro -0,45 0,42 0 0,25 0,9 {madera marron} ladea -90\ncaja 0,3 0 0 0,06 0,43 0,512 metal negro espejo\ncaja 0 0,34 0,25 0,11 0,13 0,02 laton redondo 0,006\ncaja 0 0,4 0 0,91 0,03 0,51 metal negro\n"},
    {"caja", "paquete", "caja 0 0 0 0,45 0,32 0,35 {papel beige} redondo 0,004 rugoso 0,95\ncaja 0 0,002 0 0,06 0,3195 0,352 papel marron claro redondo 0,001 rugoso 0,3\n"},
    {"pelota", "balon bola", "esfera 0 0,11 0 0,11 {goma rojo} rugoso 0,45\n"},
    {"espada", "", "caja 0 0,188 0 0,045 0,86 0,006 {acero} redondo 0,0028\ncaja 0 0,168 0 0,2 0,024 0,03 laton redondo 0,008\ncilindro 0 0,038 0 0,014 0,13 cuero marron\nesfera 0 0,023 0 0,023 laton\n"},
    {"corona", "", "torno 0 0 0 0,088 0 0,09 0,002 0,09 0,03 0,09 0,03 0,086 0,03 0,086 0,002 {oro}\ncono 0,088 0,028 0 0,018 0,06 0,002 {oro}\ncono -0,088 0,028 0 0,018 0,06 0,002 {oro}\ncono 0 0,028 0,088 0,018 0,06 0,002 {oro}\ncono 0 0,028 -0,088 0,018 0,06 0,002 {oro}\n"
                     "esfera 0,088 0,09 0 0,008 vidrio rojo espejo\nesfera 0 0,09 0,088 0,008 vidrio rojo\nesfera 0 0,09 -0,088 0,008 vidrio rojo\n"},
    {"guitarra", "", "cilindro 0 0,2 -0,05 0,2 0,1 {madera} inclina 90 redondo 0,008\ncilindro 0 0,48 -0,05 0,145 0,1 {madera} inclina 90 redondo 0,008\ncilindro 0 0,36 0,0505 0,048 0,001 plastico negro inclina 90\ncaja 0 0,42 0,045 0,055 0,56 0,022 madera oscuro\ncaja 0 0,97 0,035 0,085 0,17 0,018 madera oscuro\n"
                       "caja 0 0,13 0,053 0,13 0,022 0,012 madera oscuro\ncilindro -0,0175 0,14 0,069 0,0007 0,85 laton repite 6 0,007 0 0\n"},
    {"banco", "", "caja 0 0,43 0,02 1,6 0,028 0,09 {madera} repite 4 0 0 0,105\ncaja 0 0,55 -0,03 1,6 0,09 0,028 {madera} repite 3 0 0,12 -0,02 inclina -10\ncaja 0,62 0 0,17 0,05 0,43 0,42 metal negro espejo redondo 0,012\ncaja 0,62 0,4 -0,05 0,05 0,48 0,04 metal negro espejo inclina -10\n"},
    {"valla", "cerca", "caja -0,9 0 0 0,09 0,95 0,02 {madera blanco} redondo 0,006 repite 13 0,15 0 0\ncaja 0 0,25 -0,025 2 0,08 0,03 {madera blanco}\ncaja 0 0,68 -0,025 2 0,08 0,03 {madera blanco}\n"},
    {"piedra", "roca", "esfera 0 0,19 0 0,34 0,22 0,26 {piedra}\nesfera 0,2 0,14 0,1 0,2 0,15 0,17 {piedra}\nesfera -0,2 0,13 0,06 0,19 0,13 0,2 {piedra}\n"},
    {"columna", "pilar", "caja 0 0 0 0,62 0,12 0,62 {marmol} redondo 0,01\ntorno 0 0,12 0 0,29 0 0,3 0,04 0,25 0,1 0,24 0,2 0,215 2,2 0,22 2,3 0,28 2,38 0,28 2,42 {marmol}\ncaja 0 2,54 0 0,62 0,12 0,62 {marmol} redondo 0,01\n"},
    {"cubo", "balde papelera", "torno 0 0 0 0,1 0 0,102 0,002 0,14 0,28 0,147 0,285 0,14 0,287 0,136 0,28 0,098 0,006 0,001 0,006 {metal gris}\ntubo 0,004 -0,14 0,27 0 -0,1 0,4 0 0 0,45 0 0,1 0,4 0 0,14 0,27 0 metal\n"},
    {"lampara de mesa", "flexo lamparita", "cilindro 0 0 0 0,075 0,016 {laton}\ncilindro 0 0,016 0 0,009 0,3 {laton}\nesfera 0 0,34 0 0,032 papel crema brilla 25\ntorno 0 0,26 0 0,145 0 0,095 0,19 tela crema brilla 0,8\n"},
    {"copa de vino", "", "torno 0 0 0 0,036 0 0,034 0,003 0,005 0,012 0,004 0,09 0,03 0,11 0,039 0,15 0,033 0,2 0,033 0,2 0,0318 0,2 0,0375 0,15 0,028 0,113 0,001 0,1 {vidrio}\ntorno 0 0,103 0 0,001 0 0,025 0,011 0,035 0,035 0,036 0,042 0,001 0,042 vidrio granate\n"},
    {"mochila", "", "cojin 0 0 0 0,32 0,45 0,18 {tela azul}\ncojin 0 0,05 0,1 0,24 0,2 0,08 {tela azul}\ntubo 0,014 0,08 0,42 -0,07 0,1 0,38 -0,14 0,11 0,15 -0,12 0,1 0,05 -0,07 tela negro espejo\ntubo 0,007 -0,04 0,44 0 0 0,49 0 0,04 0,44 0 tela negro\n"},
    {"avion", "", "torno 0 0,28 0 0,01 -1,6 0,14 -1,2 0,26 -0,4 0,27 0,6 0,2 1,1 0,06 1,45 0,001 1,5 {pintura blanco} inclina 90\ncaja 0 0,23 0,1 4,2 0,05 0,55 {pintura blanco} redondo 0,02\ncaja 0 0,3 -1,35 1,3 0,035 0,3 {pintura blanco} redondo 0,012\ncaja 0 0,33 -1,4 0,035 0,6 0,35 pintura rojo redondo 0,012\n"},
    {"robot", "", "caja 0 0,75 0 0,5 0,55 0,32 {pintura gris} redondo 0,05\ncaja 0 1,36 0 0,36 0,28 0,3 {pintura gris} redondo 0,06\nesfera 0,08 1,5 0,145 0,035 vidrio celeste brilla 6 espejo\ncaja 0 1,41 0,148 0,16 0,02 0,01 metal negro\ncilindro 0 1,28 0 0,07 0,1 cromo\n"
                    "tubo 0,045 0,29 1,2 0 0,38 1,05 0 0,38 0,8 0,08 metal negro espejo\nesfera 0,38 0,76 0,1 0,07 {pintura gris} espejo\ncilindro 0,13 0,08 0 0,065 0,7 metal negro espejo\ncaja 0,13 0 0,04 0,16 0,1 0,28 {pintura gris} redondo 0,03 espejo\ncilindro 0 1,64 0 0,006 0,16 cromo\nesfera 0 1,82 0 0,022 plastico rojo brilla 8\n"},
};

struct Furniture {
    std::string_view kind, names;
};
constexpr Furniture kFurniture[] = {{"coffee_table", "mesita"}, {"sofa", "sofa"}, {"armchair", "sillon butaca"}, {"stool", "taburete"}, {"chair", "silla"}, {"desk", "escritorio pupitre"}, {"table", "mesa"},
                                    {"bed", "cama"}, {"shelf", "estanteria libreria"}, {"lamp", "lampara"}, {"rug", "alfombra"}, {"counter", "encimera barra mostrador"}, {"screen", "televisor tele television"},
                                    {"picture", "cuadro"}, {"plant", "planta maceta"}};

bool named(const std::string& text, std::string_view name) { return has(text, name) || has(text, std::string(name) + "s") || has(text, std::string(name) + "es"); }

bool namedAny(const std::string& text, std::string_view list) {
    for (const std::string& w : words::split(list))
        if (w.ends_with('*') ? has(text, w) : named(text, w)) return true;
    return false;
}

double sizeIn(const std::string& t) {
    if (hasAny(t, {"gigante*", "enorme*"})) return 3;
    if (hasAny(t, {"grande*"})) return 1.35;
    if (hasAny(t, {"diminut*"})) return 0.4;
    if (hasAny(t, {"pequen*", "chic*"})) return 0.7;
    return 1;
}

/// Material y color que pide la descripción, como los escribe el nodo «Objeto por piezas».
std::string finish(const std::string& t) {
    static constexpr std::string_view kMaterials[] = {"madera", "tela", "cuero", "yeso", "marmol", "cemento", "piedra", "metal", "acero", "cromo", "laton", "oro", "cobre", "plastico", "goma", "ceramica", "papel", "vidrio", "cristal"};
    std::string out;
    for (const std::string_view m : kMaterials)
        if (has(t, m) && out.empty()) out = m;
    for (const std::string& w : words::split(t)) {
        std::string word = w;
        while (!word.empty() && (word.back() == ',' || word.back() == '.')) word.pop_back();
        if (words::color(word) && word != out) out += (out.empty() ? "" : " ") + word;
        else if (word.starts_with("oscur")) out += " oscuro";
        else if (word == "claro" || word == "clara") out += " claro";
    }
    return words::trimmed(out);
}

}  // namespace

std::vector<std::string> objects() {
    std::vector<std::string> out;
    for (const Recipe& r : kRecipes) out.emplace_back(r.name);
    for (const Furniture& f : kFurniture) out.push_back(words::split(f.names)[0]);
    std::sort(out.begin(), out.end());
    // Por dentro van sin tildes, para reconocerlos escritos de cualquier forma.
    constexpr std::pair<const char*, const char*> kSpelled[] = {{"avion", "avión"}, {"estanteria", "estantería"}, {"jarron", "jarrón"}, {"lampara", "lámpara"},
                                                               {"lampara de mesa", "lámpara de mesa"}, {"sillon", "sillón"}, {"sofa", "sofá"}, {"telefono", "teléfono"}};
    for (std::string& name : out)
        for (const auto& [plain, spelled] : kSpelled)
            if (name == plain) {
                name = spelled;
                break;
            }
    return out;
}

std::optional<Object> object(std::string_view description) {
    const std::string t = words::plain(description);
    Object out;
    out.name = words::trimmed(description);
    const double size = sizeIn(t);
    const std::string asked = finish(t);

    // Gana el nombre que aparece antes: en «mesa con libros», la mesa.
    const Recipe* recipe = nullptr;
    const Furniture* piece = nullptr;
    size_t first = std::string::npos, length = 0;
    const auto consider = [&](std::string_view name, const Recipe* r, const Furniture* f) {
        if (name.ends_with('*') || !named(t, name)) return;
        size_t at = 0;
        while ((at = t.find(name, at)) != std::string::npos && at > 0 && std::isalnum(uint8_t(t[at - 1]))) ++at;
        if (at < first || (at == first && name.size() > length)) first = at, length = name.size(), recipe = r, piece = f;
    };
    for (const Recipe& r : kRecipes) {
        consider(r.name, &r, nullptr);
        for (const std::string& w : words::split(r.others)) consider(w, &r, nullptr);
    }
    for (const Furniture& f : kFurniture)
        for (const std::string& w : words::split(f.names)) consider(w, nullptr, &f);
    if (!recipe && !piece)
        for (const Recipe& r : kRecipes)
            if (namedAny(t, r.others)) recipe = &r;
    if (piece) {
        out.type = "furniture";
        out.params = {{"kind", std::string(piece->kind)}, {"size", size}};
        const bool wood = hasAny(t, {"madera", "nogal", "roble"});
        std::optional<Vec3> color;
        for (std::string w : words::split(asked))
            if (const auto c = words::color(w)) color = c;
        if (color && has(asked, "oscuro")) color = Vec3(*color * 0.45f);
        if (color && has(asked, "claro")) color = Vec3(*color * 0.6f + Vec3::Constant(0.36f));
        const bool onlyWood = piece->kind == "table" || piece->kind == "coffee_table" || piece->kind == "desk" || piece->kind == "shelf" || piece->kind == "stool";
        if (color) out.params[wood || onlyWood ? "wood" : "color"] = *color;
        else if (wood && has(t, "oscur*")) out.params["wood"] = Vec3(0.24f, 0.14f, 0.08f);
        else if (wood && hasAny(t, {"clara", "claro"})) out.params["wood"] = Vec3(0.68f, 0.5f, 0.32f);
        if (hasAny(t, {"cuero", "piel"})) out.params["leather"] = true;
        return out;
    }
    if (!recipe) return {};
    out.type = "object";
    std::string parts;
    std::string_view usualFirst;
    for (size_t i = 0; i < recipe->parts.size(); ++i) {
        if (recipe->parts[i] != '{') {
            parts += recipe->parts[i];
            continue;
        }
        const size_t end = recipe->parts.find('}', i);
        const std::string usual(recipe->parts.substr(i + 1, end - i - 1));
        const auto same = words::split(asked);
        // Si solo pide un color, el material se queda.
        const bool material = !same.empty() && !words::color(same[0]) && same[0] != "oscuro" && same[0] != "claro";
        parts += asked.empty() ? usual : material ? asked : words::split(usual)[0] + " " + asked;
        i = end;
    }
    out.params = {{"parts", "# " + out.name + "\n" + parts}, {"size", size}};
    return out;
}

}  // namespace ff::create
