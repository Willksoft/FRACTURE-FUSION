// De texto en español a sonidos, con el alfabeto fonético que entiende la voz.
#pragma once

#include <string>
#include <string_view>

namespace ff::voice {

enum class Accent { Latin, Spain };  ///< Con seseo, o distinguiendo «casa» y «caza».

/// Escribe con palabras lo que se escribe de otra forma: «3 km» da «tres kilómetros»;
/// «Sr.», «señor»; «ADN», «a de ene»; «Felipe II», «felipe segundo».
std::u32string spelled(std::string_view utf8);

/// Sonidos del texto: letras del alfabeto fonético internacional, «ˈ» delante de cada
/// vocal acentuada, espacios entre palabras y los signos que marcan pausas y entonación.
std::u32string spanishPhones(std::string_view utf8, Accent accent = Accent::Latin);

std::u32string decodeUtf8(std::string_view text);
std::string encodeUtf8(std::u32string_view text);

}  // namespace ff::voice
