#pragma once

#include "ff/speech.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace ff {

/// (identificador, texto) de las voces que se pueden elegir.
const std::vector<std::pair<std::string, std::string>>& voices();

/// Cierto si la voz ya está en este equipo.
bool voiceInstalled();
/// Lo que falta por descargar, en bytes.
int64_t voiceDownloadBytes();
/// Descarga la voz. `progress` recibe de 0 a 1. Lanza std::runtime_error.
void installVoice(const std::function<void(double)>& progress = {}, std::stop_token stop = {});

/// Segundos que dura un texto dicho: exactos si la voz está instalada, porque lo dice
/// (y lo guarda, así que después no hay que calcularlo), y si no, aproximados.
double speechSeconds(const std::string& text, const std::string& voice, double speed);

/// Algo dicho, con lo que hace falta para mover los labios.
struct Speech {
    /// Un sonido del habla. `sound` es una letra del alfabeto fonético; ' ' es silencio.
    struct Phone {
        char32_t sound = U' ';
        float start = 0, end = 0;  ///< Segundos.
        bool stressed = false;
    };
    std::filesystem::path file;  ///< Vacío si no hay sonido.
    double seconds = 0;
    std::vector<Phone> phones;
    std::vector<float> loud;     ///< Fuerza de la voz, de 0 a 1, cada centésima de segundo.
    std::vector<Mouth> shapes;   ///< Si no se sabe qué dice: la boca cada centésima de segundo.
};

struct VoiceLine {
    std::string text, voice;
    double speed = 1;
    double pitch = 0;           ///< Semitonos.
    std::string accent = "latin";  ///< latin (seseo) | spain
};
/// Dice un texto. Lo guarda en la carpeta de datos, así que repetirlo es inmediato. Sin la
/// voz instalada devuelve tiempos aproximados y ningún archivo. Lanza std::runtime_error
/// o Cancelled.
std::shared_ptr<const Speech> speak(const VoiceLine& line, std::stop_token stop = {});

/// Una grabación. Con el texto, busca en ella cada sonido; sin él, adivina la boca por
/// cómo suena. Lanza std::runtime_error.
std::shared_ptr<const Speech> recorded(const std::filesystem::path& file, const std::string& text = {}, std::stop_token stop = {});

/// La boca en un momento de lo dicho.
Mouth mouthAt(const Speech& speech, double seconds);

}  // namespace ff
