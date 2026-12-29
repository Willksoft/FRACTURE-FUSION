#include "voice/numbers.h"

namespace ff::voice {

std::u32string cardinal(int64_t v, One one) {
    static const char32_t* const small[] = {U"cero", U"uno", U"dos", U"tres", U"cuatro", U"cinco", U"seis", U"siete", U"ocho", U"nueve", U"diez", U"once", U"doce", U"trece", U"catorce",
                                            U"quince", U"dieciséis", U"diecisiete", U"dieciocho", U"diecinueve", U"veinte", U"veintiuno", U"veintidós", U"veintitrés", U"veinticuatro",
                                            U"veinticinco", U"veintiséis", U"veintisiete", U"veintiocho", U"veintinueve"};
    static const char32_t* const tens[] = {U"", U"", U"", U"treinta", U"cuarenta", U"cincuenta", U"sesenta", U"setenta", U"ochenta", U"noventa"};
    static const char32_t* const hundreds[] = {U"", U"ciento", U"doscient", U"trescient", U"cuatrocient", U"quinient", U"seiscient", U"setecient", U"ochocient", U"novecient"};
    if (v < 0) return U"menos " + cardinal(-(v + 1) + 1, one);
    if (v < 30) {
        if (v == 1 && one != One::Alone) return one == One::Feminine ? U"una" : U"un";
        if (v == 21 && one != One::Alone) return one == One::Feminine ? U"veintiuna" : U"veintiún";
        return small[v];
    }
    if (v < 100) return tens[v / 10] + (v % 10 ? U" y " + cardinal(v % 10, one) : std::u32string());
    if (v == 100) return U"cien";
    if (v < 1000) {
        std::u32string head = hundreds[v / 100];
        if (v >= 200) head += one == One::Feminine ? U"as" : U"os";
        return head + (v % 100 ? U" " + cardinal(v % 100, one) : std::u32string());
    }
    if (v < 1'000'000) {
        const int64_t rest = v % 1000;
        return (v < 2000 ? std::u32string(U"mil") : cardinal(v / 1000, one == One::Alone ? One::Masculine : one) + U" mil") + (rest ? U" " + cardinal(rest, one) : std::u32string());
    }
    // En español un billón es un millón de millones.
    const int64_t unit = v < 1'000'000'000'000 ? 1'000'000 : 1'000'000'000'000, many = v / unit, rest = v % unit;
    const std::u32string name = unit == 1'000'000 ? U"mill" : U"bill";
    return cardinal(many, One::Masculine) + U" " + name + (many == 1 ? U"ón" : U"ones") + (rest ? U" " + cardinal(rest, one) : std::u32string());
}

std::u32string ordinal(int v, bool feminine) {
    static const char32_t* const units[] = {U"", U"primer", U"segund", U"tercer", U"cuart", U"quint", U"sext", U"séptim", U"octav", U"noven"};
    static const char32_t* const tens[] = {U"", U"décim", U"vigésim", U"trigésim", U"cuadragésim", U"quincuagésim", U"sexagésim", U"septuagésim", U"octogésim", U"nonagésim"};
    if (v < 1 || v > 99) return {};
    const std::u32string end = feminine ? U"a" : U"o";
    if (v == 11) return U"undécim" + end;
    if (v == 12) return U"duodécim" + end;
    return (v >= 10 ? tens[v / 10] + end : std::u32string()) + (v >= 10 && v % 10 ? U" " : U"") + (v % 10 ? units[v % 10] + end : std::u32string());
}

int roman(std::u32string_view text) {
    static constexpr std::pair<int, std::u32string_view> parts[] = {{100, U"C"}, {90, U"XC"}, {50, U"L"}, {40, U"XL"}, {10, U"X"}, {9, U"IX"}, {5, U"V"}, {4, U"IV"}, {1, U"I"}};
    int value = 0;
    std::u32string again;
    std::u32string_view left = text;
    for (const auto& [amount, letters] : parts)
        while (left.starts_with(letters)) {
            value += amount;
            again += letters;
            left.remove_prefix(letters.size());
        }
    if (!left.empty()) return 0;
    // Bien escrito es como se escribiría al volver: «IIII» no vale.
    again.clear();
    int rest = value;
    for (const auto& [amount, letters] : parts)
        for (; rest >= amount; rest -= amount) again += letters;
    return again == text ? value : 0;
}

}  // namespace ff::voice
