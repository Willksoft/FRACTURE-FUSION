// Mide cómo suena cada sonido del español en frases dichas por la voz del programa, de las
// que se conocen los tiempos, y escribe engine/src/voice/acoustics.cpp. Con esa tabla se
// buscan los sonidos en las grabaciones. Después comprueba el resultado con voces y
// frases que no ha usado para medir.
//
//   cmake --build build --target ff_medir_sonidos && build/bin/ff_medir_sonidos [archivo.cpp]
//
// Sin archivo, solo comprueba la tabla que hay. Necesita la voz instalada.
#include "ff/sound.h"
#include "ff/voice.h"
#include "voice/acoustics.h"
#include "voice/spanish.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string>

using namespace ff;
using namespace ff::voice;

namespace {

const char* const kTraining[] = {
    "El veloz murciélago hindú comía feliz cardillo y kiwi mientras la cigüeña tocaba el saxofón.",
    "Un chico muy pequeño gritaba en la plaza porque había perdido su globo amarillo.",
    "Fui al mercado a comprar naranjas, peras, queso fresco y un kilo de lentejas.",
    "La jefa del laboratorio guardó el informe secreto dentro de un cajón cerrado.",
    "¿Dónde pusiste la chaqueta gris? Hace un frío tremendo y tengo que salir ya.",
    "Ayer llovió toda la noche, y el río creció hasta tapar el puente viejo.",
    "Mi hermano toca la guitarra; yo prefiero bailar, cantar y dormir la siesta.",
    "¡Cuidado con el perro! Muerde a cualquiera que se acerque a la valla.",
    "Los guerreros llegaron cansados, bebieron agua y durmieron junto al fuego.",
    "Quiero que me expliques exactamente qué pasó anoche en aquel edificio.",
    "La señora Muñoz enseña inglés a los niños del barrio desde hace años.",
    "El tren salió puntual, pero nadie sabía adónde iba ni cuándo volvería.",
    "Dame la llave, abre la puerta despacio y no hagas ningún ruido.",
    "El sheriff buscó huellas en la arena y encontró una bufanda verde.",
    "Aquel viejo marinero contaba historias de ballenas, tormentas y tesoros hundidos.",
    "Hoy es jueves; mañana iremos a ver a tu abuelo Joaquín al hospital.",
    "Nunca olvidaré el sabor del chocolate caliente que hacía mi madre.",
    "Subieron por la escalera oscura hasta llegar a una habitación vacía.",
    "Si pudiera volver atrás, haría las cosas de una manera muy distinta.",
    "El huevo cayó al suelo, rodó bajo la mesa y no se rompió.",
    "Bajo la luna, el jinete cruzaba el valle con un farol en la mano.",
    "Pienso, luego existo; aunque algunos lunes tengo mis dudas.",
    "Había una vez un gigante generoso que vivía en una cueva enorme.",
    "Apaga la luz, cierra los ojos y piensa en algo bonito.",
    "Zoe y Víctor buscan zapatos azules, bolígrafos y lápices para el colegio.",
    "Rápido, dobla a la izquierda, pasa el semáforo y para delante del cine.",
};
const char* const kTesting[] = {
    "Todo el mundo sabe que el tesoro está enterrado debajo del faro.",
    "Perdona, ¿me puedes decir cómo se llega a la estación?",
    "El fantasma de la torre aparece siempre a medianoche.",
    "No tengo miedo, pero prefiero que vengas conmigo.",
    "Cuando terminó la música, la gente aplaudió durante cinco minutos.",
    "Jamás pensé que volvería a ver ese barco.",
    "¡Mira qué grande! Seguro que pesa más de cien kilos.",
    "Llevaba un vestido rojo, un sombrero de paja y zapatos blancos.",
};

/// Una voz de mujer y otra de hombre se guardan para comprobar.
bool heldOut(size_t voice) { return voices()[voice].first == "elena" || voices()[voice].first == "miguel"; }

Hearing heard(const Speech& s) {
    const Sound sound = loadSound(s.file);
    return listen(sound.samples, sound.rate);
}

struct Tally {
    double count = 0;
    std::array<double, kFeatures> sum{}, squares{};
};

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0 : v[v.size() / 2];
}

}  // namespace

int main(int count, char** arguments) {
    if (!voiceInstalled()) {
        std::cerr << "Hace falta la voz instalada\n";
        return 1;
    }
    if (count > 1) {
        std::vector<std::array<Tally, 2>> tally(kClasses);
        std::vector<double> time(kClasses), times(kClasses);
        std::vector<char32_t> letters(kClasses);
        for (char32_t c : std::u32string_view(U" aeioujwptkbdgʝmnɲfsθxʃʧlrɾ"))
            if (const int k = classOf(c == U'g' ? U'ɡ' : c); k >= 0) letters[size_t(k)] = c == U'g' ? U'ɡ' : c;
        for (size_t v = 0; v < voices().size(); ++v) {
            if (heldOut(v)) continue;
            for (size_t i = 0; i < std::size(kTraining); ++i) {
                if ((i + v) % 2) continue;
                const auto s = speak({kTraining[i], voices()[v].first, i % 4 == 0 ? 0.85 : i % 4 == 1 ? 1.15 : 1., 0, i % 3 == 0 ? "spain" : "latin"});
                const Hearing h = heard(*s);
                for (const auto& p : s->phones) {
                    const int k = classOf(p.sound);
                    if (k < 0) continue;
                    time[size_t(k)] += double(p.end - p.start) * 100;
                    ++times[size_t(k)];
                    const float middle = (p.start + p.end) / 2;
                    for (size_t f = size_t(std::lround(p.start * 100)); f < std::min(h.frames.size(), size_t(std::lround(p.end * 100))); ++f) {
                        Tally& t = tally[size_t(k)][float(f) * 0.01f < middle ? 0 : 1];
                        ++t.count;
                        for (size_t c = 0; c < size_t(kFeatures); ++c) t.sum[c] += double(h.frames[f][c]), t.squares[c] += double(h.frames[f][c]) * double(h.frames[f][c]);
                    }
                }
            }
            std::cerr << voices()[v].first << "\n";
        }
        std::ofstream out(arguments[1]);
        out << "// Escrito por tools/medir_sonidos.cpp.\n#include \"voice/acoustics.h\"\n\nnamespace ff::voice {\n\nconst Acoustics kAcoustics[kClasses][2] = {\n";
        double all = 0;
        for (double t : time) all += t;
        out.precision(4);
        for (size_t k = 0; k < size_t(kClasses); ++k) {
            out << "    {";
            for (size_t half = 0; half < 2; ++half) {
                const Tally& t = tally[k][half];
                std::string mean, precision;
                for (size_t c = 0; c < size_t(kFeatures); ++c) {
                    const double m = t.sum[c] / std::max(t.count, 1.), var = t.squares[c] / std::max(t.count, 1.) - m * m;
                    // Las gargantas de verdad varían más que las de la voz.
                    const auto number = [](double x) {
                        char text[32];
                        std::snprintf(text, sizeof text, "%.3ff", x);
                        return std::string(text);
                    };
                    mean += (c ? ", " : "") + number(m);
                    precision += (c ? ", " : "") + number(1 / std::sqrt(std::max(var, 0.) * 1.2 + 0.0025));
                }
                out << (half ? "\n     " : "") << "{{" << mean << "},\n      {" << precision << "}}" << (half ? "},\n" : ",");
            }
        }
        const auto row = [&](const char* name, const auto& value) {
            out << "const float " << name << "[kClasses] = {";
            for (size_t k = 0; k < size_t(kClasses); ++k) out << (k ? ", " : "") << std::fixed << value(k) << "f";
            out << "};\n";
        };
        out << "};\n";
        // Dos estados por sonido: cada uno dura la mitad.
        row("kStay", [&](size_t k) { return std::log(1 - 1 / std::max(1.3, time[k] / std::max(times[k], 1.) / 2)); });
        row("kShare", [&](size_t k) { return std::max(time[k] / all, 0.001); });
        out << "const char32_t kLetters[kClasses] = {";
        for (size_t k = 0; k < size_t(kClasses); ++k) out << (k ? ", " : "") << "U'" << encodeUtf8({&letters[k], 1}) << "'";
        out << "};\n\n}  // namespace ff::voice\n";
        std::cerr << "Tabla escrita. Compila otra vez y ejecuta sin archivo para comprobarla.\n";
        return 0;
    }

    std::vector<double> errors, mouths;
    double seconds = 0;
    for (size_t v = 0; v < voices().size(); ++v) {
        if (!heldOut(v)) continue;
        std::vector<double> own, lips;
        for (const char* text : kTesting) {
            const auto truth = speak({text, voices()[v].first});
            const auto found = recorded(truth->file, text), guessed = recorded(truth->file);
            seconds += truth->seconds;
            const auto said = [](const Speech& s) {
                std::vector<Speech::Phone> out;
                for (const auto& p : s.phones)
                    if (p.sound != U' ') out.push_back(p);
                return out;
            };
            const auto a = said(*truth), b = said(*found);
            if (a.size() != b.size()) std::cerr << "distinto número de sonidos: " << a.size() << " y " << b.size() << "\n";
            for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) own.push_back(std::abs(double(a[i].start - b[i].start)) * 1000);
            for (double t = 0; t < truth->seconds; t += 0.04) {
                const Mouth x = mouthAt(*truth, t), y = mouthAt(*guessed, t);
                for (size_t c = 0; c < Mouth::Count; ++c) lips.push_back(std::abs(double(x.amount[c] - y.amount[c])));
            }
        }
        double mean = 0;
        for (double x : lips) mean += x / double(lips.size());
        const auto within = [&](double ms) { return 100. * double(std::count_if(own.begin(), own.end(), [&](double e) { return e <= ms; })) / double(own.size()); };
        std::cout << voices()[v].first << ": error mediano " << median(own) << " ms; " << within(40) << " % a menos de 40 ms; sin texto, diferencia media de la boca " << mean << "\n";
        errors.insert(errors.end(), own.begin(), own.end());
    }
    std::cout << "En total, " << errors.size() << " sonidos en " << seconds << " s: error mediano " << median(errors) << " ms\n";
}
