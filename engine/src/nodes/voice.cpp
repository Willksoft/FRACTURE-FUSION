#include "ff/voice.h"

#include "ff/files.h"
#include "ff/sound.h"
#include "ff/speech.h"
#include "hash.h"
#include "nodes/nodes.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ff::nodes {
namespace {

VoiceLine lineOf(const CookContext& c) { return {c.getString("text"), c.getString("voice"), c.getFloat("speed"), c.getFloat("pitch"), c.getString("accent")}; }

/// Lo que dice el nodo, o nulo si no dice nada.
std::shared_ptr<const Speech> speechOf(const CookContext& c) {
    if (!c.getString("file").empty()) return recorded(c.getPath("file"), c.getString("text"), c.stopToken());
    if (c.getString("text").find_first_not_of(" \n\t\r") == std::string::npos) return nullptr;
    return speak(lineOf(c), c.stopToken());
}

Geometry voiceNow(CookContext& c) {
    std::shared_ptr<const Speech> speech;
    try {
        speech = speechOf(c);
    } catch (const std::runtime_error& e) {
        throw CookError(e.what());
    }
    if (!speech) c.warn("Escribe lo que dice, o elige una grabación");
    else if (c.getString("file").empty() && speech->phones.empty()) c.warn("En el texto no hay nada que se pueda leer");
    else if (speech->file.empty())
        c.warn("La voz no está instalada: los labios se mueven, pero no se oye nada. Se descarga una vez (unos " + std::to_string(voiceDownloadBytes() / 1'000'000) + " MB) y después funciona sin internet");
    Mouth mouth;
    if (speech) mouth = mouthAt(*speech, c.seconds() - c.getFloat("start"));
    // Si ahora calla, quizá hable la anterior.
    if (c.hasInput(0) && !mouth.talking)
        if (const Mouth before = Mouth::of(c.input(0)); before.talking || !speech) mouth = before;
    Geometry g;
    mouth.store(g);
    return g;
}

std::vector<SoundCue> voiceSound(const CookContext& c) {
    std::shared_ptr<const Speech> speech;
    try {
        speech = speechOf(c);
    } catch (const std::runtime_error&) {
        return {};  // el propio nodo ya explica qué pasa
    }
    if (!speech || speech->seconds <= 0) return {};
    return {{.file = speech->file, .start = c.getFloat("start"), .seconds = speech->seconds, .volume = float(c.getFloat("volume")), .who = c.getString("who"), .text = c.getString("text")}};
}

std::vector<SoundCue> plainSound(const CookContext& c) {
    if (c.getString("file").empty()) return {};
    return {{.file = c.getPath("file"), .start = c.getFloat("start"), .skip = c.getFloat("skip"), .seconds = c.getFloat("seconds"), .fadeIn = c.getFloat("fade_in"),
             .fadeOut = c.getFloat("fade_out"), .volume = float(c.getFloat("volume")), .loop = c.getBool("loop"), .who = {}, .text = {}}};
}

Geometry passThrough(CookContext& c) {
    if (c.getString("file").empty()) c.warn("Elige el archivo de sonido");
    else try {
            const double length = loadSound(c.getPath("file")).seconds();
            if (!c.getBool("loop") && c.getFloat("skip") >= length) c.warn("El archivo dura " + std::to_string(int(length)) + " s y se salta entero");
        } catch (const std::runtime_error& e) {
            throw CookError(e.what());
        }
    return c.hasInput(0) ? c.input(0) : Geometry();
}

}  // namespace

void registerVoice(Registry& registry) {
    registry.add({.id = "voice", .label = "Voz", .category = category::cinema,
                  .description = "Alguien dice una frase. Conéctala a una «Persona» para que mueva los labios. Se escribe y la dice el programa, sin internet, o se usa una grabación. Para que hable más de una vez, encadena varias.",
                  .inputs = {{"Voz anterior", true}},
                  .params = {ParamSpec::text("text", "Lo que dice", "").tip("Los signos cuentan: las comas y los puntos hacen pausas, y «¿?» y «¡!» cambian la entonación. Con una grabación, escribe lo mismo que se oye para que los labios encajen."),
                             ParamSpec::choice("voice", "Voz", voices()),
                             ParamSpec::text("who", "Quién habla", "").tip("Para los subtítulos y para saber de quién es."),
                             ParamSpec::real("start", "Empieza en (s)", 0, 0, 60).limits(0, 36000),
                             ParamSpec::real("speed", "Velocidad", 1, 0.5, 2).limits(0.5, 2),
                             ParamSpec::real("pitch", "Tono (semitonos)", 0, -6, 6).limits(-12, 12).tip("Más bajo, una persona más grande; más alto, más pequeña."),
                             ParamSpec::real("volume", "Volumen", 1, 0, 2).limits(0, 10),
                             ParamSpec::choice("accent", "Acento", {{"latin", "Latinoamericano"}, {"spain", "De España"}}).tip("De España, la zeta y la ese suenan distintas."),
                             ParamSpec::soundFile("file", "Grabación").tip("WAV, MP3, FLAC u OGG. Si hay una, suena en lugar de la voz del programa.")},
                  .cook = voiceNow,
                  // La voz puede instalarse o borrarse con el programa abierto.
                  .externalKey = [](const CookContext& c) {
                      Hasher h;
                      h.add(filesKey(c, {"file"}));
                      h.add(uint64_t(voiceInstalled()));
                      return h.value();
                  },
                  .usesTime = [](const ParamMap&) { return true; }, .sound = voiceSound});
    registry.add({.id = "sound", .label = "Sonido", .category = category::cinema,
                  .description = "Música, ambiente o un efecto. Lo que se conecta a su entrada pasa sin cambios y suena a la vez.",
                  .inputs = {{"Lo que suena con él", true}},
                  .params = {ParamSpec::soundFile("file", "Archivo").tip("WAV, MP3, FLAC u OGG."), ParamSpec::real("start", "Empieza en (s)", 0, 0, 60).limits(0, 36000),
                             ParamSpec::real("skip", "Saltar del archivo (s)", 0, 0, 60).limits(0, 36000), ParamSpec::real("seconds", "Dura (s)", 0, 0, 60).limits(0, 36000).tip("Con 0, hasta el final del archivo o, si se repite, hasta el final de la película."),
                             ParamSpec::real("volume", "Volumen", 1, 0, 2).limits(0, 10), ParamSpec::real("fade_in", "Entra poco a poco (s)", 0, 0, 5).limits(0, 600),
                             ParamSpec::real("fade_out", "Se va poco a poco (s)", 0, 0, 5).limits(0, 600), ParamSpec::boolean("loop", "Se repite", false)},
                  .cook = passThrough, .externalKey = [](const CookContext& c) { return filesKey(c, {"file"}); }, .sound = plainSound});
}

}  // namespace ff::nodes
