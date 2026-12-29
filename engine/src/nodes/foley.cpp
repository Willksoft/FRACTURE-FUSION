#include "ff/foley.h"

#include "ff/library.h"
#include "nodes/nodes.h"

#include <atomic>
#include <cstdio>

namespace ff::nodes {
namespace {

foley::Effect effectOf(const CookContext& c) {
    return {c.getString("kind"), c.getString("material"), c.getFloat("seconds"), c.getFloat("intensity"), c.getFloat("size"), c.getFloat("distance"), c.getFloat("room"), c.getInt("seed")};
}

/// Lo hecho se guarda: la misma receta no se calcula dos veces.
std::filesystem::path fileOf(const foley::Effect& e, std::stop_token stop) {
    constexpr int kVersion = 1;  // Se sube al cambiar cómo suenan los efectos.
    char recipe[256];
    std::snprintf(recipe, sizeof recipe, "%d|%s|%s|%.3f|%.3f|%.3f|%.3f|%.3f|%d", kVersion, e.kind.c_str(), e.material.c_str(), e.seconds, e.intensity, e.size, e.distance, e.room, e.seed);
    uint64_t hash = 1469598103934665603ull;
    for (const char* p = recipe; *p; ++p) hash = (hash ^ uint8_t(*p)) * 1099511628211ull;
    char name[64];
    std::snprintf(name, sizeof name, "%016llx.wav", static_cast<unsigned long long>(hash));
    const auto folder = library::folder() / "sonidos", path = folder / name;
    std::error_code error;
    if (std::filesystem::exists(path, error)) return path;
    std::filesystem::create_directories(folder, error);
    static std::atomic<int> count{0};
    const auto half = folder / (std::string(name) + "." + std::to_string(std::hash<std::string>{}(path.string()) % 1000) + std::to_string(++count) + ".tmp");
    foley::saveWav24(foley::make(e, stop), half);
    std::filesystem::rename(half, path, error);
    if (error) {
        std::filesystem::remove(half, error);
        if (!std::filesystem::exists(path, error)) throw CookError("No se puede guardar el sonido en " + folder.string());
    }
    return path;
}

}  // namespace

void registerFoley(Registry& registry) {
    std::vector<std::pair<std::string, std::string>> kinds;
    for (const foley::Kind& k : foley::kinds()) kinds.emplace_back(k.id, k.label);
    registry.add({.id = "foley", .label = "Efecto de sonido", .category = category::cinema,
                  .description = "Crea el sonido desde cero: explosiones, pasos, criaturas, tormentas, motores, ambientes o música. No usa grabaciones, así que es tuyo. Cada variación suena distinta.",
                  .inputs = {{"Lo que suena con él", true}},
                  .params = {ParamSpec::choice("kind", "Sonido", kinds), ParamSpec::choice("material", "Material", foley::materials()).tip("En pasos, golpes y puertas."),
                             ParamSpec::real("start", "Empieza (s)", 0, 0, 60).limits(0, 36000), ParamSpec::real("seconds", "Dura (s)", 0, 0, 30).limits(0, 36000).tip("0: lo que dure ese sonido."),
                             ParamSpec::real("volume", "Volumen", 1, 0, 2).limits(0, 10), ParamSpec::real("intensity", "Intensidad", 0.6, 0, 1).limits(0, 1), ParamSpec::real("size", "Tamaño", 0.5, 0, 1).limits(0, 1).tip("Lo grande suena más grave."),
                             ParamSpec::real("distance", "Distancia", 0, 0, 1).limits(0, 1), ParamSpec::real("room", "Reverberación", 0.2, 0, 1).limits(0, 1), ParamSpec::integer("seed", "Variación", 1, 1, 100).limits(0, 1000000),
                             ParamSpec::real("fade_in", "Entra poco a poco (s)", 0, 0, 5).limits(0, 600), ParamSpec::real("fade_out", "Se va poco a poco (s)", 0, 0, 5).limits(0, 600)},
                  .cook = [](CookContext& c) { return c.hasInput(0) ? c.input(0) : Geometry{}; },
                  .sound = [](const CookContext& c) {
                      foley::Effect e = effectOf(c);
                      SoundCue cue;
                      cue.start = c.getFloat("start"), cue.volume = float(c.getFloat("volume")), cue.fadeIn = c.getFloat("fade_in"), cue.fadeOut = c.getFloat("fade_out");
                      for (const foley::Kind& k : foley::kinds()) {
                          if (k.id != e.kind) continue;
                          // Un fondo largo repite un trozo; no hace falta calcular una hora de lluvia.
                          const bool song = k.id.starts_with("musica");
                          cue.seconds = e.seconds > 0 ? e.seconds : k.seconds;
                          if (k.ambient && !song) cue.loop = cue.seconds > k.seconds, e.seconds = cue.loop ? k.seconds : e.seconds;
                          else if (song) e.seconds = std::min(cue.seconds, 300.0), cue.loop = cue.seconds > e.seconds;
                      }
                      cue.file = fileOf(e, c.stopToken());
                      return std::vector{cue};
                  }});
}

}  // namespace ff::nodes
