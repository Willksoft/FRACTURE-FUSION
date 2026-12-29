#include "voice/kokoro.h"

namespace ff::voice {

// El modelo solo trae tres voces en español. Las demás toman el timbre de una voz de otro
// idioma y la entonación de una española, y así hablan sin acento extranjero marcado.
const std::vector<Recipe>& recipes() {
    static const std::vector<Recipe> all{
        {"dora", "Dora · mujer", {{"ef_dora", 1.f}}, {{"ef_dora", 1.f}}},
        {"lucia", "Lucía · mujer joven", {{"af_heart", 1.f}}, {{"ef_dora", 1.f}}, 1.5, 1.04},
        {"sara", "Sara · mujer, voz grave", {{"if_sara", 1.f}}, {{"ef_dora", 1.f}}, -2},
        {"elena", "Elena · mujer mayor", {{"bf_emma", 1.f}}, {{"ef_dora", 1.f}}, -3.5, 0.9},
        {"alex", "Álex · hombre", {{"em_alex", 1.f}}, {{"em_alex", 1.f}}},
        {"mateo", "Mateo · hombre joven", {{"im_nicola", 1.f}}, {{"em_alex", 1.f}}, 2.5, 1.05},
        {"miguel", "Miguel · hombre, voz suave", {{"am_michael", 1.f}}, {{"em_alex", 1.f}}},
        {"bruno", "Bruno · hombre, voz grave", {{"am_onyx", 1.f}}, {{"em_alex", 1.f}}, -2},
        {"santa", "Nicolás · hombre mayor", {{"em_santa", 1.f}}, {{"em_santa", 1.f}}, -2, 0.9},
        {"nico", "Nico · niño", {{"af_heart", 1.f}, {"if_sara", 1.f}}, {{"ef_dora", 1.f}}, 4.5},
    };
    return all;
}

}  // namespace ff::voice
