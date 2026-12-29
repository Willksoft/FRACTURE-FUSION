#include "voice/spanish.h"

#include "voice/numbers.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

namespace ff::voice {
namespace {

using Text = std::u32string;
using View = std::u32string_view;

char32_t lower(char32_t c) {
    if ((c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return c + 32;
    return c;
}
Text lower(View text) {
    Text out(text);
    for (char32_t& c : out) c = lower(c);
    return out;
}
bool upper(char32_t c) { return lower(c) != c; }
bool digit(char32_t c) { return c >= U'0' && c <= U'9'; }
bool letter(char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0x17F && c != 0xD7 && c != 0xF7); }
bool in(char32_t c, View set) { return set.find(c) != View::npos; }
bool vowel(char32_t c) { return in(c, U"aeiouáéíóúü"); }

/// Nombre de cada letra.
View nameOf(char32_t c) {
    // Con tilde, para que se digan con fuerza y no como la preposición «de».
    static const std::map<char32_t, View> names{
        {U'a', U"á"}, {U'b', U"bé"}, {U'c', U"cé"}, {U'd', U"dé"}, {U'e', U"é"}, {U'f', U"efe"}, {U'g', U"gé"}, {U'h', U"hache"}, {U'i', U"í"}, {U'j', U"jota"},
        {U'k', U"ká"}, {U'l', U"ele"}, {U'm', U"eme"}, {U'n', U"ene"}, {U'ñ', U"eñe"}, {U'o', U"ó"}, {U'p', U"pé"}, {U'q', U"cú"}, {U'r', U"erre"}, {U's', U"ese"},
        {U't', U"té"}, {U'u', U"ú"}, {U'v', U"uve"}, {U'w', U"doble uve"}, {U'x', U"equis"}, {U'y', U"yé"}, {U'z', U"zeta"}};
    const auto it = names.find(c);
    return it == names.end() ? View() : it->second;
}

/// Se escriben con punto, que no es el final de la frase.
const std::map<Text, Text, std::less<>>& abbreviations() {
    static const std::map<Text, Text, std::less<>> all{
        {U"sr", U"señor"}, {U"sra", U"señora"}, {U"srta", U"señorita"}, {U"sres", U"señores"}, {U"dr", U"doctor"}, {U"dra", U"doctora"}, {U"dres", U"doctores"}, {U"d", U"don"},
        {U"dña", U"doña"}, {U"ud", U"usted"}, {U"uds", U"ustedes"}, {U"vd", U"usted"}, {U"vds", U"ustedes"}, {U"prof", U"profesor"}, {U"profa", U"profesora"}, {U"lic", U"licenciado"},
        {U"ing", U"ingeniero"}, {U"arq", U"arquitecto"}, {U"gral", U"general"}, {U"cap", U"capitán"}, {U"tte", U"teniente"}, {U"sgto", U"sargento"}, {U"pdte", U"presidente"}, {U"sto", U"santo"},
        {U"sta", U"santa"}, {U"etc", U"etcétera"}, {U"pág", U"página"}, {U"págs", U"páginas"}, {U"núm", U"número"}, {U"tel", U"teléfono"}, {U"tlf", U"teléfono"}, {U"av", U"avenida"},
        {U"avda", U"avenida"}, {U"aprox", U"aproximadamente"}, {U"máx", U"máximo"}, {U"mín", U"mínimo"}, {U"dpto", U"departamento"}, {U"depto", U"departamento"}, {U"izq", U"izquierda"},
        {U"dcha", U"derecha"}, {U"vol", U"volumen"}, {U"ej", U"ejemplo"}, {U"cía", U"compañía"}, {U"min", U"minutos"}, {U"seg", U"segundos"}, {U"vs", U"versus"}};
    return all;
}

/// Palabras de otros idiomas que se oyen a menudo, escritas como suenan.
const std::map<Text, Text, std::less<>>& foreign() {
    static const std::map<Text, Text, std::less<>> all{
        {U"ok", U"okéi"}, {U"okay", U"okéi"}, {U"okey", U"okéi"}, {U"wifi", U"güifi"}, {U"web", U"güeb"}, {U"show", U"shou"}, {U"software", U"sófgüer"}, {U"hardware", U"járgüer"},
        {U"marketing", U"márketin"}, {U"whatsapp", U"guásap"}, {U"facebook", U"féisbuk"}, {U"youtube", U"yutúb"}, {U"google", U"gúguel"}, {U"iphone", U"áifon"}, {U"email", U"iméil"},
        {U"online", U"onláin"}, {U"sandwich", U"sánguich"}, {U"sándwich", U"sánguich"}, {U"pizza", U"pitsa"}, {U"pizzas", U"pitsas"}, {U"jazz", U"yas"}, {U"hobby", U"jobi"}, {U"hello", U"jelóu"},
        {U"bye", U"bai"}, {U"michael", U"máikel"}, {U"john", U"yon"}, {U"johnny", U"yoni"}, {U"james", U"yéims"}, {U"jack", U"yak"}, {U"george", U"yorch"}, {U"charlie", U"charli"}, {U"peter", U"píter"},
        {U"harry", U"jarri"}, {U"jennifer", U"yénifer"}, {U"kevin", U"kevin"}, {U"mr", U"míster"}, {U"mrs", U"mísis"}, {U"baby", U"beibi"}, {U"sexy", U"sexi"}, {U"sheriff", U"shérif"}, {U"cowboy", U"káuboi"},
        {U"zombie", U"sombi"}, {U"zombies", U"sombis"}, {U"hacker", U"jáker"}, {U"hackers", U"jákers"}, {U"weekend", U"wíkend"}, {U"party", U"parti"}, {U"dj", U"diyéi"}, {U"sr", U"señor"}, {U"sra", U"señora"},
        {U"eeuu", U"estados unidos"}, {U"km", U"kilómetros"}, {U"kg", U"kilos"}, {U"hollywood", U"jóligud"}, {U"new", U"niu"}, {U"york", U"york"}, {U"washington", U"guáshinton"}, {U"robot", U"robot"},
        // La equis que suena como jota.
        {U"méxico", U"méjico"}, {U"mexico", U"méjico"}, {U"mexicano", U"mejicano"}, {U"mexicana", U"mejicana"}, {U"mexicanos", U"mejicanos"}, {U"mexicanas", U"mejicanas"}, {U"texas", U"tejas"},
        {U"texano", U"tejano"}, {U"texana", U"tejana"}, {U"oaxaca", U"guajaca"}, {U"ximena", U"jimena"}, {U"xavier", U"javier"}, {U"ximénez", U"jiménez"}};
    return all;
}

/// Se dicen sin acento, apoyadas en la palabra que sigue.
bool weak(View word) {
    static const std::set<Text, std::less<>> all{
        U"el", U"la", U"los", U"las", U"un", U"una", U"unos", U"unas", U"de", U"del", U"a", U"al", U"en", U"con", U"por", U"para", U"sin", U"sobre", U"entre", U"desde", U"hasta", U"hacia", U"según", U"tras",
        U"y", U"e", U"o", U"u", U"ni", U"que", U"si", U"pero", U"mas", U"sino", U"porque", U"pues", U"como", U"cuando", U"donde", U"quien", U"quienes", U"cual", U"aunque", U"mientras",
        U"me", U"te", U"se", U"lo", U"le", U"les", U"nos", U"os", U"mi", U"tu", U"su", U"mis", U"tus", U"sus", U"don", U"san", U"tan", U"he", U"has", U"ha", U"han", U"hemos"};
    return all.contains(word);
}

/// Cierto si unas siglas se pueden leer como una palabra: «ONU», pero no «ADN».
bool readable(View word) {
    const size_t vowels = size_t(std::count_if(word.begin(), word.end(), vowel));
    if (vowels == 0 || vowels == word.size() || word.size() < 3) return false;
    if (!vowel(word.back()) && !in(word.back(), U"nslrdz")) return false;
    size_t run = 0;
    for (size_t i = 0; i < word.size(); ++i) {
        run = vowel(word[i]) ? 0 : run + 1;
        const bool start = i < 2 && run == 2, end = i + 1 == word.size() && run == 2;
        if (run > 2 || end || (start && !(in(word[1], U"lr") && in(word[0], U"bcdfgpt")))) return false;
    }
    return true;
}

struct Unit {
    View sign, one, many;
    bool feminine = false;
};
constexpr Unit kUnits[] = {
    {U"km/h", U"kilómetro por hora", U"kilómetros por hora"}, {U"km", U"kilómetro", U"kilómetros"}, {U"kg", U"kilo", U"kilos"}, {U"cm", U"centímetro", U"centímetros"}, {U"mm", U"milímetro", U"milímetros"},
    {U"ml", U"mililitro", U"mililitros"}, {U"mg", U"miligramo", U"miligramos"}, {U"min", U"minuto", U"minutos"}, {U"seg", U"segundo", U"segundos"}, {U"hs", U"hora", U"horas", true}, {U"GB", U"giga", U"gigas"}, {U"MB", U"mega", U"megas"},
    {U"TB", U"tera", U"teras"}, {U"Hz", U"hercio", U"hercios"}, {U"°C", U"grado", U"grados"}, {U"ºC", U"grado", U"grados"}, {U"°", U"grado", U"grados"}, {U"m²", U"metro cuadrado", U"metros cuadrados"},
    {U"m", U"metro", U"metros"}, {U"h", U"hora", U"horas", true}, {U"s", U"segundo", U"segundos"}, {U"g", U"gramo", U"gramos"}, {U"l", U"litro", U"litros"}, {U"L", U"litro", U"litros"},
    {U"%", U"por ciento", U"por ciento"}, {U"€", U"euro", U"euros"}, {U"$", U"dólar", U"dólares"}, {U"£", U"libra", U"libras", true}};

/// Recorre el texto y lo va escribiendo con palabras.
struct Speller {
    Text s, out;
    size_t i = 0;
    bool shouting = false;  ///< Todo en mayúsculas: no son siglas.

    char32_t at(size_t k) const { return k < s.size() ? s[k] : U'\0'; }
    size_t digits(size_t from) const {
        size_t k = from;
        while (digit(at(k))) ++k;
        return k - from;
    }
    int64_t value(size_t from, size_t count) const {
        int64_t v = 0;
        for (size_t k = 0; k < count; ++k) v = v * 10 + int64_t(s[from + k] - U'0');
        return v;
    }
    void word(View w) {
        if (!out.empty() && out.back() != U' ') out += U' ';
        out += w;
        out += U' ';
    }
    Text each(size_t from, size_t count) const {
        Text all;
        for (size_t k = 0; k < count; ++k) all += (k ? U" " : U"") + cardinal(int64_t(s[from + k] - U'0'));
        return all;
    }
    /// Palabra que sigue, sin adelantar.
    Text following(size_t from) const {
        while (at(from) == U' ') ++from;
        Text w;
        while (letter(at(from))) w += lower(s[from++]);
        return w;
    }
    Text previous() const {
        size_t end = out.size();
        while (end > 0 && out[end - 1] == U' ') --end;
        size_t start = end;
        while (start > 0 && letter(out[start - 1])) --start;
        return out.substr(start, end - start);
    }
    One agree(const Text& noun) const {
        static const std::set<Text, std::less<>> no{U"de", U"a", U"y", U"o", U"en", U"al", U"por", U"con", U"es", U"son", U"que", U"más", U"menos", U"para", U"como", U"se", U"ya", U"no", U"era", U"está"};
        static const std::set<Text, std::less<>> men{U"día", U"días", U"problema", U"problemas", U"mapa", U"mapas", U"planeta", U"planetas", U"programa", U"programas", U"idioma", U"idiomas", U"metro", U"kilo"};
        static const std::set<Text, std::less<>> women{U"vez", U"veces", U"mujeres", U"mujer", U"noche", U"noches", U"clase", U"clases", U"canciones", U"naves", U"luces", U"flores", U"tarde", U"partes", U"horas"};
        if (noun.empty() || no.contains(noun)) return One::Alone;
        if (women.contains(noun)) return One::Feminine;
        if (men.contains(noun)) return One::Masculine;
        return noun.ends_with(U"a") || noun.ends_with(U"as") || noun.ends_with(U"ción") || noun.ends_with(U"dad") || noun.ends_with(U"dades") ? One::Feminine : One::Masculine;
    }

    bool date() {
        static const char32_t* const months[] = {U"enero", U"febrero", U"marzo", U"abril", U"mayo", U"junio", U"julio", U"agosto", U"septiembre", U"octubre", U"noviembre", U"diciembre"};
        const size_t a = digits(i);
        const char32_t mark = at(i + a);
        if (a > 2 || (mark != U'/' && mark != U'-')) return false;
        const size_t b = digits(i + a + 1), c = i + a + 1 + b;
        if (b < 1 || b > 2 || at(c) != mark) return false;
        const size_t y = digits(c + 1);
        const int64_t day = value(i, a), month = value(i + a + 1, b);
        if ((y != 4 && y != 2) || day < 1 || day > 31 || month < 1 || month > 12) return false;
        word((day == 1 ? Text(U"primero") : cardinal(day)) + U" de " + months[month - 1] + U" de " + cardinal(value(c + 1, y) + (y == 2 ? 2000 : 0)));
        i = c + 1 + y;
        return true;
    }
    bool time() {
        const size_t a = digits(i);
        if (a > 2 || at(i + a) != U':' || digits(i + a + 1) != 2 || value(i, a) > 24 || value(i + a + 1, 2) > 59) return false;
        const int64_t minutes = value(i + a + 1, 2);
        word(cardinal(value(i, a), One::Feminine));
        if (minutes > 0) word(minutes < 10 ? U"cero " + cardinal(minutes) : cardinal(minutes));
        i += a + 3;
        if (at(i) == U':' && digits(i + 1) == 2) {
            word(U"y " + cardinal(value(i + 1, 2)) + U" segundos");
            i += 3;
        }
        return true;
    }
    bool fraction() {
        const size_t a = digits(i);
        if (a != 1 || at(i + 1) != U'/' || digits(i + 2) != 1) return false;
        const int64_t up = value(i, 1), down = value(i + 2, 1);
        static const char32_t* const parts[] = {U"medio", U"tercio", U"cuarto", U"quinto", U"sexto", U"séptimo", U"octavo", U"noveno"};
        if (up < 1 || down < 2 || up >= down) return false;
        word(cardinal(up, One::Masculine) + U" " + parts[down - 2] + (up > 1 ? U"s" : U""));
        i += 3;
        return true;
    }

    void number(View currency) {
        if (currency.empty() && (date() || time() || fraction())) return;
        size_t count = digits(i);
        const size_t start = i;
        // Muchas cifras seguidas o un cero delante: un teléfono o una clave.
        if (count > 12 || (count > 1 && s[i] == U'0')) {
            word(each(i, count));
            i += count;
            return;
        }
        int64_t whole = value(i, count);
        i += count;
        // Punto o coma de los miles: siempre de tres en tres cifras.
        if (const char32_t mark = at(i); (mark == U'.' || mark == U',') && count <= 3 && s[start] != U'0' && digits(i + 1) == 3)
            for (int groups = 0; groups < 4 && at(i) == mark && digits(i + 1) == 3; ++groups) {
                whole = whole * 1000 + value(i + 1, 3);
                i += 4;
            }
        Text decimals;
        int64_t cents = -1;
        if ((at(i) == U',' || at(i) == U'.') && digit(at(i + 1))) {
            const size_t places = digits(i + 1);
            decimals = at(i) == U',' ? U" coma " : U" punto ";
            decimals += places <= 2 && at(i + 1) != U'0' ? cardinal(value(i + 1, places)) : each(i + 1, places);
            if (places == 2) cents = value(i + 1, 2);
            i += 1 + places;
        }
        // Ordinales: 1.º, 2ª, 3er, 4to.
        if (decimals.empty()) {
            const size_t skip = at(i) == U'.' && in(at(i + 1), U"ºª") ? 1 : 0;
            const Text tail = following(i);
            size_t used = 0;
            bool feminine = false, shortened = false;
            if (in(at(i + skip), U"ºª°") && !letter(at(i + skip + 1))) used = skip + 1, feminine = at(i + skip) == U'ª';
            else if (letter(at(i)))
                for (const View end : {View(U"er"), View(U"ro"), View(U"ra"), View(U"do"), View(U"da"), View(U"to"), View(U"ta"), View(U"mo"), View(U"ma"), View(U"vo"), View(U"va"), View(U"no"), View(U"na")})
                    if (tail == end) used = 2, feminine = end.back() == U'a', shortened = end == U"er";
            // «20°» son grados; «1°» y «2°», casi siempre, primero y segundo.
            if (used == 1 && at(i) == U'°' && (whole > 10 || whole == 0)) used = 0;
            if (const Text name = whole < 100 ? ordinal(int(whole), feminine) : Text(); used > 0 && !name.empty()) {
                word(shortened ? name.substr(0, name.size() - 1) : name);
                i += used;
                return;
            }
        }
        const Unit* unit = nullptr;
        for (const Unit& u : kUnits) {
            if (!currency.empty()) {
                if (u.sign == currency) unit = &u;
                continue;
            }
            const size_t from = at(i) == U' ' ? i + 1 : i;
            if (s.compare(from, u.sign.size(), u.sign) != 0) continue;
            const char32_t next = at(from + u.sign.size());
            if (letter(next) || digit(next)) continue;
            // «5 l» puede ser otra cosa, pero «5 a» o «3 y» no son medidas y no están en la lista.
            unit = &u;
            i = from + u.sign.size();
            break;
        }
        if (unit) {
            const bool money = in(unit->sign[0], U"€$£"), aside = !decimals.empty() && !(money && cents > 0);
            const One one = unit->sign == U"%" || aside ? One::Alone : unit->feminine ? One::Feminine : One::Masculine;
            word(cardinal(whole, one) + (money && cents > 0 ? Text() : decimals));
            word(whole == 1 && decimals.empty() ? unit->one : whole >= 1'000'000 && whole % 1'000'000 == 0 ? U"de " + Text(unit->many) : Text(unit->many));
            if (money && cents > 0) word(U"con " + cardinal(cents));
            return;
        }
        word(cardinal(whole, decimals.empty() ? agree(following(i)) : One::Alone) + decimals);
        // Entre dos números, el guion separa.
        if (at(i) == U'-' && digit(at(i + 1))) ++i;
    }

    void letters() {
        size_t end = i;
        while (letter(at(end))) ++end;
        const Text raw = s.substr(i, end - i), low = lower(raw);
        const bool capitals = raw.size() > 1 && std::all_of(raw.begin(), raw.end(), upper);
        const Text before = previous();
        // E. U., EE. UU.
        if ((raw == U"EE" || raw == U"EUA") && (raw == U"EUA" || s.compare(end, 4, U". UU") == 0 || s.compare(end, 3, U".UU") == 0)) {
            word(U"estados unidos");
            if (raw == U"EE") {
                end = s.find(U"UU", end) + 2;
                if (at(end) == U'.') ++end;
            }
            i = end;
            return;
        }
        if (raw == U"p" && s.compare(end, 5, U". ej.") == 0) {
            word(U"por ejemplo");
            i = end + 5;
            return;
        }
        if (at(end) == U'.')
            if (const auto it = abbreviations().find(low); it != abbreviations().end() && !(low == U"d" && !upper(raw[0])) && !(low == U"min" || low == U"seg")) {
                word(it->second);
                i = end;
                // El punto solo termina la frase si detrás empieza otra.
                size_t next = end + 1;
                while (at(next) == U' ') ++next;
                static const std::set<Text, std::less<>> titles{U"etc", U"aprox", U"máx", U"mín", U"izq", U"dcha"};
                if (next < s.size() && s[next] != U'\n' && (!titles.contains(low) || !upper(s[next]))) ++i;
                return;
            }
        i = end;
        if (low == U"n" && in(at(end), U"º°")) {
            ++i;
            return word(U"número");
        }
        if (raw == U"C" && at(end) == U'/') {
            ++i;
            return word(U"calle");
        }
        if (const int v = capitals || (raw.size() == 1 && upper(raw[0]) && in(raw[0], U"IVX")) ? roman(raw) : 0; v > 0 && !shouting && !before.empty()) {
            static const std::set<Text, std::less<>> counted{U"siglo", U"siglos", U"capítulo", U"tomo", U"acto", U"parte", U"episodio", U"escena", U"temporada", U"volumen", U"fase", U"tipo", U"mundial", U"título", U"nivel"};
            const bool count = counted.contains(lower(before));
            if (count || upper(before[0])) {
                const bool woman = before.ends_with(U"a") || before == U"Isabel" || before == U"Mundial";
                return word(!count && v <= 10 ? ordinal(v, woman) : before == U"Mundial" && v <= 10 ? ordinal(v, true) : cardinal(v));
            }
        }
        if (const auto it = foreign().find(low); it != foreign().end()) return word(it->second);
        const bool consonant = raw.size() == 1 && !vowel(low[0]) && low[0] != U'y';
        const bool noVowels = std::none_of(low.begin(), low.end(), [](char32_t c) { return vowel(c) || c == U'y'; });
        if (consonant || (capitals && !(shouting ? !noVowels : readable(low)) && low.size() <= 6)) {
            for (char32_t c : low)
                if (const View name = nameOf(c); !name.empty()) word(name);
            return;
        }
        // Una palabra pegada a la anterior por un número, como «mp3», va suelta.
        if (!out.empty() && letter(out.back())) out += U' ';
        out += raw;
    }

    Text run() {
        const size_t big = size_t(std::count_if(s.begin(), s.end(), upper)), all = size_t(std::count_if(s.begin(), s.end(), letter));
        shouting = big == all && all > 6;
        while (i < s.size()) {
            const char32_t c = s[i];
            if (in(c, U"$€£") && digit(at(i + 1))) {
                ++i;
                number(View(&s[i - 1], 1));
            } else if (digit(c)) number({});
            else if (letter(c)) letters();
            else {
                ++i;
                if (c == U'-' && digit(at(i)) && (i < 2 || s[i - 2] == U' ')) word(U"menos");
                else if (c == U'&') word(U"y");
                else if (c == U'+') word(U"más");
                else if (c == U'=') word(U"igual a");
                else if (c == U'%') word(U"por ciento");
                else if (c == U'@') word(U"arroba");
                else if (c == U'#') word(U"número");
                else if (c == U'€') word(U"euros");
                else out += c;
            }
        }
        return out;
    }
};

/// Sonidos de una palabra en minúsculas.
struct Word {
    const Text& w;
    bool spain;
    Text out = {};
    struct Nucleus {
        size_t place;  ///< Dónde va la marca de acento.
        bool accent;
    };
    std::vector<Nucleus> nuclei = {};

    char32_t at(size_t k) const { return k < w.size() ? w[k] : U'\0'; }
    static char32_t plain(char32_t c) {
        switch (c) {
            case U'á': case U'à': case U'â': case U'ä': case U'ã': case U'å': return U'a';
            case U'é': case U'è': case U'ê': case U'ë': return U'e';
            case U'í': case U'ì': case U'î': case U'ï': return U'i';
            case U'ó': case U'ò': case U'ô': case U'ö': case U'õ': case U'ø': return U'o';
            case U'ú': case U'ù': case U'û': case U'ü': return U'u';
            default: return c;
        }
    }
    bool isVowel(size_t k) const { return in(plain(at(k)), U"aeiou"); }
    /// Letra anterior o siguiente sin contar la hache, que no suena.
    size_t after(size_t k) const { return at(k + 1) == U'h' && isVowel(k + 2) ? k + 2 : k + 1; }
    bool softens(char32_t next) const { return in(plain(next), U"ei"); }

    /// Sonido que va delante, para saber si «b», «d» y «g» se cierran del todo.
    bool open() const { return !out.empty() && in(out.back(), U"aeioujwɾrsθxlfβðɣIAYWɪʊ"); }

    void vowelsFrom(size_t& i) {
        // Se toma el grupo entero de vocales seguidas y se separa en sílabas.
        std::vector<size_t> group{i};
        for (size_t k = after(i); isVowel(k) || (at(k) == U'y' && !isVowel(k + 1) && k > group.back()); k = after(k)) {
            group.push_back(k);
            if (at(k) == U'y') break;
        }
        const auto weakAt = [&](size_t g) { return in(at(group[g]), U"iuüy"); };
        std::vector<bool> glide(group.size(), false);
        for (size_t g = 0; g < group.size(); ++g) {
            if (!weakAt(g)) continue;
            const bool same = g + 1 < group.size() && plain(at(group[g])) == plain(at(group[g + 1]));
            const bool nextStrong = g + 1 < group.size() && !same, previousStrong = g > 0 && !glide[g - 1];
            // En «iu» y «ui» manda la segunda.
            glide[g] = nextStrong || previousStrong;
        }
        if (std::all_of(glide.begin(), glide.end(), [](bool b) { return b; })) glide.back() = false;
        for (size_t g = 0; g < group.size(); ++g) {
            const char32_t letter = at(group[g]), sound = letter == U'y' ? U'i' : plain(letter);
            if (glide[g]) {
                const bool rising = g + 1 < group.size() && !glide[g + 1];
                out += sound == U'i' ? (rising ? U'j' : U'ɪ') : (rising ? U'w' : U'ʊ');
                continue;
            }
            nuclei.push_back({out.size(), in(letter, U"áéíóúâêîôûàèìòù")});
            out += sound;
        }
        i = group.back() + 1;
    }

    void run() {
        const char32_t c = spain ? U'θ' : U's';
        for (size_t i = 0; i < w.size();) {
            const char32_t l = w[i], n = at(i + 1);
            if (isVowel(i)) {
                if (i == 0 && l == U'i' && isVowel(1) && at(1) != U'i') {  // «iodo»
                    out += U'ʝ';
                    ++i;
                    continue;
                }
                vowelsFrom(i);
                continue;
            }
            size_t used = 1;
            switch (l) {
                case U'b': case U'v': case U'w':
                    if (l == U'w') out += U'w';
                    else out += open() ? U'β' : U'b';
                    if (n == U'b' || n == U'v') used = 2;
                    break;
                case U'c':
                    if (n == U'h') out += U'ʧ', used = 2;
                    else if (softens(n)) out += c;
                    else {
                        out += U'k';
                        if (n == U'k') used = 2;
                    }
                    break;
                case U'ç': out += U's'; break;
                case U'd': out += open() && out.back() != U'l' ? U'ð' : U'd'; break;
                case U'f': out += U'f'; if (n == U'f') used = 2; break;
                case U'g':
                    if (softens(n)) out += U'x';
                    else {
                        out += open() ? U'ɣ' : U'ɡ';
                        if (n == U'u' && softens(at(i + 2))) used = 2;
                        else if (n == U'ü' && softens(at(i + 2))) out += U'w', used = 2;
                        else if (n == U'g') used = 2;
                    }
                    break;
                case U'h':
                    if (i == 0 && n == U'i' && at(2) == U'e') out += U'ʝ', used = 2;       // hielo
                    else if (i == 0 && n == U'u' && softens(at(2))) out += U'w', used = 2;  // huevo
                    break;
                case U'j': out += U'x'; break;
                case U'k': out += U'k'; if (n == U'k') used = 2; break;
                case U'l':
                    if (n == U'l' && at(i + 2) != U'\0') out += U'ʝ', used = 2;
                    else {
                        out += U'l';
                        if (n == U'l') used = 2;
                    }
                    break;
                case U'm': out += U'm'; if (n == U'm') used = 2; break;
                case U'n':
                    if (in(n, U"kgqj") || (n == U'c' && !softens(at(i + 2)) && at(i + 2) != U'h')) out += U'ŋ';
                    else if (in(n, U"pbvm") && n != U'\0') out += n == U'm' ? U'n' : U'm';
                    else out += U'n';
                    if (n == U'n') used = 2;
                    break;
                case U'ñ': out += U'ɲ'; break;
                case U'p':
                    if (n == U'h') out += U'f', used = 2;
                    else if (i == 0 && n == U's') break;  // psicólogo
                    else {
                        out += U'p';
                        if (n == U'p') used = 2;
                    }
                    break;
                case U'q':
                    out += U'k';
                    if (n == U'u' && softens(at(i + 2))) used = 2;
                    break;
                case U'r':
                    if (n == U'r') out += U'r', used = 2;
                    else out += i == 0 || in(at(i - 1), U"nls") ? U'r' : U'ɾ';
                    break;
                case U's':
                    if (n == U'h') out += U'ʃ', used = 2;
                    else if (!spain && n == U'c' && softens(at(i + 2))) out += U's', used = 2;  // escena
                    else {
                        out += U's';
                        if (n == U's') used = 2;
                    }
                    break;
                case U't':
                    out += U't';
                    if (n == U'h' || n == U't') used = 2;
                    break;
                case U'x':
                    if (i == 0) out += U's';
                    else if (!spain && ((n == U'c' && softens(at(i + 2))))) out += U'k', out += U's', used = 2;  // excelente
                    else out += U'k', out += U's';
                    break;
                case U'y':
                    if (isVowel(i + 1)) out += U'ʝ';
                    else {
                        nuclei.push_back({out.size(), false});
                        out += U'i';
                    }
                    break;
                case U'z': out += c; if (n == U'z') used = 2; break;
                default: break;
            }
            i += used;
        }
    }

    Text stressed(bool wanted) {
        if (nuclei.empty() || !wanted) return out;
        size_t main = nuclei.size() - 1;
        size_t second = nuclei.size();
        const auto accent = std::find_if(nuclei.begin(), nuclei.end(), [](const Nucleus& n) { return n.accent; });
        const char32_t last = w.back();
        const bool plainEnd = in(plain(last), U"aeiou") || last == U'n' || last == U's';
        const auto usual = [&](size_t count, bool penultimate) { return count >= 2 && penultimate ? count - 2 : count - 1; };
        if (w.ends_with(U"mente") && nuclei.size() >= 4) {
            // «fácilmente» tiene dos acentos.
            main = nuclei.size() - 2;
            second = accent != nuclei.end() ? size_t(accent - nuclei.begin()) : usual(nuclei.size() - 2, in(w[w.size() - 6], U"aeo"));
        } else if (accent != nuclei.end()) main = size_t(accent - nuclei.begin());
        else main = usual(nuclei.size(), plainEnd);
        Text result = out;
        const size_t first = nuclei[main].place;
        result.insert(first, 1, U'ˈ');
        if (second < main) result.insert(nuclei[second].place, 1, U'ˌ');
        return result;
    }
};

}  // namespace

std::u32string decodeUtf8(std::string_view text) {
    Text out;
    for (size_t i = 0; i < text.size();) {
        const auto b = uint8_t(text[i]);
        const size_t extra = b < 0x80 ? 0 : b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
        char32_t c = extra == 0 ? b : extra == 1 ? b & 31 : extra == 2 ? b & 15 : b & 7;
        size_t k = 1;
        for (; k <= extra && i + k < text.size() && (uint8_t(text[i + k]) & 0xC0) == 0x80; ++k) c = c << 6 | (uint8_t(text[i + k]) & 63);
        i += k;
        // macOS escribe a veces la tilde separada de su letra.
        static const std::map<std::pair<char32_t, char32_t>, char32_t> joined{
            {{U'a', 0x301}, U'á'}, {{U'e', 0x301}, U'é'}, {{U'i', 0x301}, U'í'}, {{U'o', 0x301}, U'ó'}, {{U'u', 0x301}, U'ú'}, {{U'n', 0x303}, U'ñ'}, {{U'u', 0x308}, U'ü'},
            {{U'A', 0x301}, U'Á'}, {{U'E', 0x301}, U'É'}, {{U'I', 0x301}, U'Í'}, {{U'O', 0x301}, U'Ó'}, {{U'U', 0x301}, U'Ú'}, {{U'N', 0x303}, U'Ñ'}, {{U'U', 0x308}, U'Ü'}};
        if (!out.empty() && c >= 0x300 && c < 0x370) {
            if (const auto it = joined.find({out.back(), c}); it != joined.end()) out.back() = it->second;
            continue;
        }
        if (c == 0xA0 || c == 0x202F || c == U'\t' || c == U'\r') c = U' ';
        if (c == 0 || c == 0xAD || c == 0x200B || c == 0xFEFF) continue;
        out += c;
    }
    return out;
}

std::string encodeUtf8(std::u32string_view text) {
    std::string out;
    for (char32_t c : text) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 63));
        else if (c < 0x10000) out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
        else out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 63)), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
    }
    return out;
}

std::u32string spelled(std::string_view utf8) {
    Speller speller{decodeUtf8(utf8), {}};
    return speller.run();
}

std::u32string spanishPhones(std::string_view utf8, Accent accent) {
    const Text text = spelled(utf8);
    Text out;
    size_t since = 0;  // palabras desde la última pausa
    const auto mark = [&](char32_t c) {
        while (!out.empty() && out.back() == U' ') out.pop_back();
        if (out.empty()) return;
        // De dos signos seguidos queda el que más dice.
        static constexpr View rank = U",;:—….!?";
        if (const size_t before = rank.find(out.back()); before != View::npos) {
            if (rank.find(c) > before) out.back() = c;
        } else out += c;
        since = 0;
    };
    for (size_t i = 0; i < text.size();) {
        const char32_t c = text[i];
        if (letter(c)) {
            Text w;
            for (; i < text.size() && letter(text[i]); ++i) {
                const char32_t l = lower(text[i]);
                // «Nooooo» se queda en dos.
                if (w.size() >= 2 && l == w.back() && l == w[w.size() - 2]) continue;
                w += l;
            }
            size_t next = i;
            while (next < text.size() && (text[next] == U' ' || in(text[next], U"»”\")'"))) ++next;
            const bool last = next >= text.size() || !(letter(text[next]) || in(text[next], U"«“\"('¿¡"));
            const bool light = weak(w) && !last;
            Word word{w, accent == Accent::Spain};
            word.run();
            Text sound = word.stressed(!light);
            if (word.nuclei.empty()) {
                // «Shhh», «mmm»: se alarga; lo demás se deletrea.
                if (w.starts_with(U"sh")) sound = U"ʃʃʃ";
                else if (w.starts_with(U"mm") || w == U"hm" || w == U"hmm" || w == U"m") sound = U"mmm";
                else if (w.starts_with(U"ss")) sound = U"sss";
                else {
                    sound.clear();
                    for (char32_t l : w) {
                        const Text name(nameOf(l));
                        if (name.empty()) continue;
                        Word one{name, accent == Accent::Spain};
                        one.run();
                        sound += (sound.empty() ? U"" : U" ") + one.stressed(true);
                    }
                }
            }
            if (sound.empty()) continue;
            if (!out.empty() && out.back() != U' ') out += U' ';
            out += sound;
            ++since;
            continue;
        }
        ++i;
        const bool dots = c == U'.' && i + 1 < text.size() && text[i] == U'.' && text[i + 1] == U'.';
        if (dots) {
            while (i < text.size() && text[i] == U'.') ++i;
            mark(U'…');
        } else if (in(c, U".,;:!?…")) mark(c);
        else if (c == U'\n') mark(U'.');
        else if (in(c, U"—–()[]") || (c == U'-' && (i >= text.size() || text[i] == U' '))) mark(U',');
        else if (c == U'¿' || c == U'¡') {
            if (since > 0) mark(U',');
        }
    }
    while (!out.empty() && in(out.back(), U" ,;:")) out.pop_back();
    if (!out.empty() && !in(out.back(), U".!?…")) out += U'.';
    return out;
}

}  // namespace ff::voice
