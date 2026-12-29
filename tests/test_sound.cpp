// Sonido y voz: leer, mezclar, reproducir, meterlo en el vídeo, y del texto a los labios.
#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/image.h"
#include "ff/library.h"
#include "ff/player.h"
#include "ff/sequence.h"
#include "ff/sound.h"
#include "ff/voice.h"
#include "ffmpeg.h"
#include "script/process.h"
#include "video.h"
#include "voice/align.h"
#include "voice/numbers.h"
#include "voice/spanish.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <thread>

using namespace ff;
using namespace fftest;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kTurn = 2 * std::numbers::pi;

Sound tone(double hz, double seconds, float volume = 0.5f, int rate = 48000, int channels = 1) {
    Sound s{rate, channels, {}};
    for (int i = 0; i < int(seconds * rate); ++i)
        for (int c = 0; c < channels; ++c) s.samples.push_back(volume * float(std::sin(kTurn * hz * i / rate)));
    return s;
}

/// Cuánto suena una frecuencia en un tramo del primer canal: la altura de su onda.
double strength(const Sound& s, double hz, double from, double to) {
    double a = 0, b = 0, n = 0;
    for (auto i = size_t(from * s.rate); i < std::min(s.frames(), size_t(to * s.rate)); ++i, ++n) {
        const double x = double(s.samples[i * size_t(s.channels)]), angle = kTurn * hz * double(i) / s.rate;
        a += x * std::cos(angle);
        b += x * std::sin(angle);
    }
    return n > 0 ? 2 * std::hypot(a, b) / n : 0;
}

float loudest(const Sound& s, double from = 0, double to = 1e9) {
    float top = 0;
    for (auto i = size_t(from * s.rate) * size_t(s.channels); i < s.samples.size() && double(i) < to * s.rate * s.channels; ++i) top = std::max(top, std::abs(s.samples[i]));
    return top;
}

void setData(const std::string& value) {
#ifdef _WIN32
    _putenv_s("FF_DATA", value.c_str());
#else
    if (value.empty()) unsetenv("FF_DATA");
    else setenv("FF_DATA", value.c_str(), 1);
#endif
}

/// Como en un equipo que todavía no ha descargado la voz.
struct NoVoice : TempDir {
    std::string before;
    NoVoice() {
        if (const char* old = std::getenv("FF_DATA")) before = old;
        setData(toUtf8(path));
    }
    ~NoVoice() { setData(before); }
};

std::string phones(const std::string& text, voice::Accent accent = voice::Accent::Latin) { return voice::encodeUtf8(voice::spanishPhones(text, accent)); }
std::string words(const std::string& text) {
    std::string out;
    for (char c : voice::encodeUtf8(voice::spelled(text)))
        if (c != ' ' || (!out.empty() && out.back() != ' ')) out += c;
    while (out.ends_with(' ')) out.pop_back();
    for (size_t at = 1; at < out.size(); ++at)
        if ((out[at] == ',' || out[at] == '.') && out[at - 1] == ' ') out.erase(at - 1, 1);
    return out;
}

const std::filesystem::path kData = FF_TEST_DATA;

/// Vídeo de dos segundos con un destello y un pitido a la vez, en el fotograma 25.
void flashAndBeep(const std::filesystem::path& path) {
    SequenceWriter w(path, 1, 48, 24);
    Sound beep{48000, 2, std::vector<float>(96000 * 2)};
    for (size_t i = 48000; i < 48000 + 4000; ++i)
        for (size_t c = 0; c < 2; ++c) beep.samples[2 * i + c] = 0.6f * float(std::sin(kTurn * 1000 * double(i - 48000) / 48000));
    w.sound(beep);
    for (int f = 1; f <= 48; ++f) {
        Image im{64, 48, std::vector<uint8_t>(64 * 48 * 4, f == 25 || f == 26 ? 255 : 0)};
        for (size_t i = 3; i < im.rgba.size(); i += 4) im.rgba[i] = 255;
        w.add(im, f);
    }
    w.finish();
}

int firstBright(const std::filesystem::path& avi) {
    const int count = readVideoFrame(avi, 0).count;
    for (int f = 0; f < count; ++f)
        if (const Image im = readVideoFrame(avi, f).image; im.rgba[size_t(im.width * (im.height / 2) + im.width / 2) * 4] > 128) return f;
    return -1;
}

double firstHeard(const Sound& s) {
    for (size_t i = 0; i < s.frames(); ++i)
        if (std::abs(s.samples[i * size_t(s.channels)]) > 0.1f) return double(i) / s.rate;
    return -1;
}

/// Pista de sonido de un AVI hecho por el programa.
Sound soundOf(const std::filesystem::path& avi) {
    const std::string b = readFile(avi);
    Sound s{48000, 2, {}};
    const auto number = [&](size_t at) {
        uint32_t v = 0;
        std::memcpy(&v, b.data() + at, 4);
        return size_t(v);
    };
    size_t at = b.find("movi") + 4;
    while (at + 8 < b.size() && b.compare(at, 4, "idx1") != 0) {
        const size_t size = number(at + 4);
        if (b.compare(at, 4, "01wb") == 0)
            for (size_t i = 0; i + 1 < size; i += 2) {
                int16_t v = 0;
                std::memcpy(&v, b.data() + at + 8 + i, 2);
                s.samples.push_back(float(v) / 32768.f);
            }
        at += 8 + size + (size & 1);
    }
    return s;
}

}  // namespace

TEST_CASE("sonido: WAV de ida y vuelta, y los demás formatos", "[sound]") {
    TempDir dir;
    Sound s = tone(440, 0.25, 0.5f, 22050, 2);
    s.samples[10] = 3;  // no da la vuelta al pasarse
    saveWav(s, dir.path / "a.wav");
    const Sound back = loadSound(dir.path / "a.wav");
    CHECK(back.rate == 22050);
    CHECK(back.channels == 2);
    REQUIRE(back.samples.size() == s.samples.size());
    CHECK(back.samples[10] > 0.99f);
    CHECK(std::abs(back.samples[4001] - s.samples[4001]) < 1e-3f);

    for (const char* name : {"tono.flac", "tono.mp3", "tono.ogg"}) {
        INFO(name);
        const Sound t = loadSound(kData / name);
        CHECK(t.rate == 44100);
        CHECK(t.channels == 2);
        CHECK(t.seconds() == Approx(0.5).margin(0.06));
        CHECK(strength(t, 440, 0.1, 0.4) == Approx(0.354).margin(0.03));
    }
    CHECK_THROWS(loadSound(dir.path / "nada.wav"));
    dir.write("roto.wav", "RIFF1234WAVEfmt esto no es sonido");
    dir.write("vacio.mp3", "");
    CHECK_THROWS(loadSound(dir.path / "roto.wav"));
    CHECK_THROWS(loadSound(dir.path / "vacio.mp3"));
}

TEST_CASE("sonido: cambiar la frecuencia no cambia el tono ni inventa otros", "[sound]") {
    const Sound up = resampled(tone(1000, 0.5, 0.5f, 44100), 48000);
    CHECK(up.frames() == 24000);
    CHECK(strength(up, 1000, 0.1, 0.4) == Approx(0.5).margin(0.002));
    // 9 kHz no cabe en 16 000 Hz: sin filtro aparecería como 7 kHz.
    const Sound down = resampled(tone(9000, 0.5, 0.5f, 48000), 16000);
    CHECK(loudest(down, 0.1, 0.4) < 0.005f);
    CHECK(strength(resampled(tone(3000, 0.5, 0.5f, 48000), 16000), 3000, 0.1, 0.4) == Approx(0.5).margin(0.005));
}

TEST_CASE("mezcla: cada cosa suena en su sitio", "[sound]") {
    TempDir dir;
    const auto file = dir.path / "a.wav", low = dir.path / "b.wav";
    saveWav(tone(1000, 1, 0.4f), file);
    saveWav(tone(300, 1, 0.4f, 44100, 2), low);
    const Sound m = mix({{.file = file, .start = 0.5, .seconds = 0.5}, {.file = low, .start = 1.5, .volume = 0.5f}, {.file = {}, .start = 0, .seconds = 1, .text = "sin voz"}}, 2);
    CHECK(m.rate == 48000);
    CHECK(m.channels == 2);
    CHECK(m.frames() == 96000);
    CHECK(loudest(m, 0, 0.499) == 0);
    CHECK(strength(m, 1000, 0.55, 0.95) == Approx(0.4).margin(0.004));
    CHECK(loudest(m, 1.001, 1.49) == 0);
    CHECK(strength(m, 300, 1.55, 1.95) == Approx(0.2).margin(0.004));
    CHECK_THROWS(mix({{.file = dir.path / "no.wav"}}, 1));

    // Saltarse el principio, repetir y los fundidos.
    const Sound loop = mix({{.file = file, .skip = 0.75, .loop = true}}, 3);
    CHECK(strength(loop, 1000, 2.5, 2.9) == Approx(0.4).margin(0.004));
    const Sound fade = mix({{.file = file, .fadeIn = 0.4, .fadeOut = 0.4}}, 1);
    CHECK(loudest(fade, 0, 0.05) < 0.1f);
    CHECK(loudest(fade, 0.45, 0.55) == Approx(0.4f).margin(0.01));
    CHECK(loudest(fade, 0.96, 1) < 0.1f);
}

TEST_CASE("mezcla: muchas cosas a la vez no se saturan", "[sound]") {
    TempDir dir;
    const auto file = dir.path / "a.wav";
    saveWav(tone(500, 1, 0.9f), file);
    std::vector<SoundCue> cues{{.file = file, .volume = 0.3f}};
    for (int k = 0; k < 4; ++k) cues.push_back({.file = file, .start = 0.4, .seconds = 0.2});
    const Sound m = mix(cues, 1);
    CHECK(loudest(m) <= 0.98f);
    CHECK(loudest(m, 0.45, 0.55) > 0.8f);
    // Lejos del golpe no cambia nada, y en él la onda sigue siendo limpia, sin recortes.
    CHECK(strength(m, 500, 0.1, 0.35) == Approx(0.27).margin(0.002));
    CHECK(strength(m, 1500, 0.45, 0.55) < 0.02);
}

TEST_CASE("banda sonora: un tramo suelto empieza donde toca", "[sound]") {
    const std::vector<SoundCue> cues{{.start = 1, .seconds = 4, .fadeIn = 2, .text = "larga"}, {.start = 0, .seconds = 1, .text = "antes"}, {.start = 9, .text = "después"}, {.start = 5, .text = "dentro"}};
    const auto part = between(cues, 2, 8);
    REQUIRE(part.size() == 2);
    CHECK(part[0].start == 0);
    CHECK(part[0].skip == 1);
    CHECK(part[0].seconds == 3);
    CHECK(part[0].fadeIn == 1);
    CHECK(part[1].start == 3);
    CHECK_THAT(subtitles(part, 6), ContainsSubstring("00:00:00,000 --> 00:00:03,000\nlarga") && ContainsSubstring("00:00:03,000 --> 00:00:06,000\ndentro"));
}

TEST_CASE("reproductor: su reloj avanza, se para y se mueve", "[sound]") {
    using namespace std::chrono_literals;
    Player p(Player::Output::Nothing);
    CHECK_FALSE(p.playing());
    p.play();  // sin nada que sonar
    CHECK_FALSE(p.playing());
    p.load(tone(440, 0.6, 0.1f, 48000, 2));
    CHECK(p.seconds() == Approx(0.6));
    p.play();
    CHECK(p.problem().empty());
    CHECK(p.playing());
    double last = 0;
    for (int k = 0; k < 6; ++k) {
        std::this_thread::sleep_for(20ms);
        CHECK(p.position() >= last);
        last = p.position();
    }
    CHECK(last > 0.02);
    CHECK(last < 0.6);
    p.pause();
    const double held = p.position();
    std::this_thread::sleep_for(40ms);
    CHECK(p.position() == held);
    p.seek(0.5);
    CHECK(p.position() == Approx(0.5));
    p.play();
    for (int k = 0; k < 200 && p.playing(); ++k) std::this_thread::sleep_for(20ms);
    CHECK_FALSE(p.playing());
    CHECK(p.position() == Approx(0.6));
    // Con la tarjeta de verdad puede haberla o no, pero el reloj avanza igual.
    Player real;
    real.setVolume(0);
    real.load(tone(440, 5, 0.1f));
    real.play();
    CHECK(real.playing());
    for (int k = 0; k < 100 && real.position() <= 0; ++k) std::this_thread::sleep_for(20ms);
    CHECK(real.position() > 0);
}

TEST_CASE("vídeo con sonido: el pitido y el destello van juntos", "[sound]") {
    TempDir dir;
    const auto avi = dir.path / "v.avi";
    flashAndBeep(avi);
    CHECK(readVideoFrame(avi, 0).count == 48);
    CHECK(firstBright(avi) == 24);
    const Sound s = soundOf(avi);
    CHECK(s.frames() == 96000);
    CHECK(firstHeard(s) == Approx(1).margin(0.001));

    // El sonido se da antes que las imágenes.
    SequenceWriter w(dir.path / "x.avi", 1, 2, 24);
    w.add(Image{4, 4, std::vector<uint8_t>(64)}, 1);
    CHECK_THROWS(w.sound(tone(440, 1)));

    if (!ffmpegFound()) SKIP("sin ffmpeg no hay MP4");
    const auto mp4 = dir.path / "v.mp4", wav = dir.path / "v.wav";
    flashAndBeep(mp4);
    CHECK(firstBright(playableVideo(mp4)) == 24);
    const auto process = script::Process::start(script::findPrograms("ffmpeg").front(), {"-nostdin", "-loglevel", "quiet", "-y", "-i", toUtf8(mp4), toUtf8(wav)});
    REQUIRE(process);
    CHECK(process->wait() == 0);
    // Un fotograma son 42 ms; el comienzo del pitido no se desvía ni 3.
    CHECK(firstHeard(loadSound(wav)) == Approx(1).margin(0.003));
}

TEST_CASE("nodo de sonido: pasa la geometría y dice cuándo suena", "[sound]") {
    TempDir dir;
    saveWav(tone(440, 2), dir.path / "a.wav");
    Bench b;
    const NodeId box = b.add("box");
    const NodeId first = b.add("sound", {{"file", toUtf8(dir.path / "a.wav")}, {"start", 1.0}, {"skip", 0.5}, {"seconds", 1.0}, {"volume", 0.7}, {"fade_out", 0.2}}, {box});
    const NodeId second = b.add("sound", {{"file", toUtf8(dir.path / "a.wav")}, {"loop", true}}, {first});
    CHECK(b.geometry(second).primCount() == b.geometry(box).primCount());
    const auto cues = soundtrack(b.graph, second, {});
    REQUIRE(cues.size() == 2);
    CHECK(cues[0].loop);
    CHECK(cues[1].start == 1);
    CHECK(cues[1].skip == 0.5);
    CHECK(cues[1].volume == Approx(0.7f));
    CHECK(b.warning(b.add("sound")) != "");
    CHECK_THAT(b.error(b.add("sound", {{"file", std::string("no-existe.wav")}})), ContainsSubstring("no-existe.wav"));
}

TEST_CASE("números y abreviaturas se leen como los leería una persona", "[voice]") {
    CHECK(words("Son 21 casas y 21 libros, o 21.") == "Son veintiuna casas y veintiún libros, o veintiuno.");
    CHECK(words("1.234.567 personas") == "un millón doscientas treinta y cuatro mil quinientas sesenta y siete personas");
    CHECK(words("100, 101 y 1000") == "cien, ciento uno y mil");
    CHECK(words("mide 1,75 m y pesa 70 kg") == "mide uno coma setenta y cinco metros y pesa setenta kilos");
    CHECK(words("a las 10:30, el 25%") == "a las diez treinta, el veinticinco por ciento");
    CHECK(words("$1.250,50") == "mil doscientos cincuenta dólares con cincuenta");
    CHECK(words("el 21/05/1527") == "el veintiuno de mayo de mil quinientos veintisiete");
    CHECK(words("Felipe II y el siglo XXI") == "Felipe segundo y el siglo veintiuno");
    CHECK(words("Isabel II, 1.º y 3er") == "Isabel segunda, primero y tercer");
    CHECK(words("El Sr. López y la Dra. Gil.") == "El señor López y la doctora Gil.");
    CHECK(words("la ONU, el ADN y la TV") == "la ONU, el á dé ene y la té uve");
    CHECK(words("EE. UU. está a -5 °C") == "estados unidos está a menos cinco grados");
    CHECK(words("007 llamó") == "cero cero siete llamó");
    CHECK(words("¡ESTO ES UN GRITO!") == "¡ESTO ES UN GRITO!");
    CHECK(voice::encodeUtf8(voice::cardinal(2'000'000'000'000)) == "dos billones");
    CHECK(voice::encodeUtf8(voice::cardinal(-16)) == "menos dieciséis");
    CHECK_NOTHROW(words("999999999999999999999999 1/ 5: 3.. 4,, $ € 12:99 31/02/99 0/0 -"));
    CHECK(voice::roman(U"IIII") == 0);
    CHECK(voice::roman(U"XLIX") == 49);
}

TEST_CASE("del español a los sonidos", "[voice]") {
    CHECK(phones("Hola, ¿qué tal?") == "ˈola, kˈe tˈal?");
    CHECK(phones("perro pero roca alrededor") == "pˈero peɾo rˈoka alreðeðˈoɾ.");
    CHECK(phones("guerra, pingüino, agua, gente") == "ɡˈera, piŋɡwˈino, ˈaɣwa, xˈente.");
    CHECK(phones("queso, cielo, zapato, casa") == "kˈeso, sjˈelo, sapˈato, kˈasa.");
    CHECK(phones("queso, cielo, zapato, casa", voice::Accent::Spain) == "kˈeso, θjˈelo, θapˈato, kˈasa.");
    CHECK(phones("lluvia, yo, rey, muy") == "ʝˈuβja, ʝˈo, rˈeɪ, mwˈi.");
    CHECK(phones("examen, xilófono, México") == "eksˈamen, silˈofono, mˈexiko.");
    CHECK(phones("día, dio, ciudad, aún, baúl") == "dˈia, djˈo, sjuðˈað, aˈun, baˈul.");
    CHECK(phones("canción, árbol, reloj, café") == "kansjˈon, ˈaɾβol, relˈox, kafˈe.");
    CHECK(phones("hielo hueso ahora") == "ʝˈelo wˈeso aˈoɾa.");
    CHECK(phones("fácilmente") == "fˌasilmˈente.");
    CHECK(phones("la casa de mi madre") == "la kˈasa de mi mˈaðɾe.");
    CHECK(phones("Espera... —dijo—. ¡Ya!") == "espˈeɾa… dˈixo. ʝˈa!");
    CHECK(phones("") == "");
    CHECK(phones("¿?¡! ... —") == "");
    CHECK(phones("nin\xCC\x83o") == phones("niño"));  // la tilde separada de su letra
    CHECK_NOTHROW(phones("\xff\xfe\x80 日本 🙂 \xc3"));
}

TEST_CASE("voz sin instalar: los labios se mueven y se avisa", "[voice]") {
    NoVoice data;
    CHECK_FALSE(voiceInstalled());
    CHECK(voiceDownloadBytes() > 50'000'000);
    CHECK(speechSeconds("Hola, buenos días.", "dora", 1) == Approx(1.5).margin(0.6));
    CHECK(speechSeconds("Hola, buenos días.", "dora", 2) < speechSeconds("Hola, buenos días.", "dora", 1) * 0.7);

    Bench b;
    b.graph.setTimeline({240, 25});
    const NodeId first = b.add("voice", {{"text", std::string("Mamá.")}, {"who", std::string("Ana")}});
    const NodeId second = b.add("voice", {{"text", std::string("¿Papá?")}, {"start", 3.0}, {"who", std::string("Luis")}}, {first});
    CHECK_THAT(b.warning(first), ContainsSubstring("no está instalada"));
    const auto cues = soundtrack(b.graph, second, {});
    REQUIRE(cues.size() == 2);
    CHECK(cues[0].who == "Ana");
    CHECK(cues[0].file.empty());
    CHECK(cues[1].start == 3);
    CHECK_THAT(subtitles(cues, 10), ContainsSubstring("Mamá.") && ContainsSubstring("¿Papá?"));
    CHECK(loudest(mix(cues, 5)) == 0);

    const auto mouth = [&](int frame) { return Mouth::of(*b.cooker.cook(b.graph, second, {}, {}, frame).geometry); };
    float open = 0, closed = 0, later = 0;
    for (int f = 1; f <= 20; ++f) open = std::max(open, mouth(f).amount[Mouth::Open]), closed = std::max(closed, mouth(f).amount[Mouth::Closed]);
    for (int f = 76; f <= 95; ++f) later = std::max(later, mouth(f).amount[Mouth::Open]);
    CHECK(open > 0.5f);
    CHECK(closed > 0.9f);
    CHECK(later > 0.5f);  // la segunda
    const Mouth rest = mouth(55);
    CHECK_FALSE(rest.talking);
    for (float v : rest.amount) CHECK(v < 0.01f);
    CHECK(b.warning(b.add("voice")) != "");
}

TEST_CASE("labios: cada sonido con su forma, un poco antes de oírse", "[voice]") {
    Speech s;
    const char32_t sounds[] = {U' ', U'p', U'a', U'f', U'i', U'm', U'u', U'o', U' '};
    float t = 0;
    for (char32_t c : sounds) {
        const float length = c == U' ' ? 0.4f : 0.12f;
        s.phones.push_back({c, t, t + length, true});
        t += length;
    }
    s.seconds = double(t);
    s.loud.assign(size_t(t * 100) + 1, 0.8f);
    const auto at = [&](size_t i) { return mouthAt(s, double(s.phones[i].start + s.phones[i].end) / 2 - 0.045).amount; };
    CHECK(at(1)[Mouth::Closed] == 1);
    CHECK(at(1)[Mouth::Open] == 0);
    CHECK(at(2)[Mouth::Open] > 0.5f);
    CHECK(at(2)[Mouth::Closed] < 0.3f);
    CHECK(at(3)[Mouth::TeethLip] > 0.9f);
    CHECK(at(4)[Mouth::Wide] > 0.45f);
    CHECK(at(5)[Mouth::Closed] == 1);
    CHECK(at(6)[Mouth::Pucker] > 0.4f);
    CHECK(at(7)[Mouth::Round] > 0.4f);
    CHECK(mouthAt(s, 0.1).amount[Mouth::Open] < 0.01f);
    CHECK(mouthAt(s, 0.38).amount[Mouth::Closed] > 0.9f);  // la «p» empieza en 0,4
    CHECK(mouthAt(s, -5).amount[Mouth::Open] == 0);
    CHECK(mouthAt(s, 50).amount[Mouth::Open] == 0);
    // Sin saltos: a 100 imágenes por segundo la boca no cambia de golpe.
    for (double x = 0; x < s.seconds; x += 0.01) {
        const Mouth a = mouthAt(s, x), b = mouthAt(s, x + 0.01);
        for (size_t c = 0; c < Mouth::Count; ++c) CHECK(std::abs(a.amount[c] - b.amount[c]) < 0.45f);
    }
}

TEST_CASE("voz instalada: dice la frase, la guarda y sabe cuándo suena cada sonido", "[voice]") {
    if (!voiceInstalled()) SKIP("la voz no está instalada en este equipo");
    // Una frase corta: calcularla cuesta uno o dos segundos.
    const auto s = speak({"Mamá, abre la puerta.", "dora"});
    REQUIRE(std::filesystem::exists(s->file));
    CHECK(s->seconds > 0.9);
    CHECK(s->seconds < 3);
    CHECK(speechSeconds("Mamá, abre la puerta.", "dora", 1) == s->seconds);
    const Sound sound = loadSound(s->file);
    CHECK(sound.seconds() == Approx(s->seconds).margin(0.001));
    CHECK(loudest(sound) > 0.2f);
    CHECK(loudest(sound) <= 0.96f);

    std::string said;
    float last = 0;
    for (const auto& p : s->phones) {
        if (p.sound != U' ') said += voice::encodeUtf8({&p.sound, 1});
        CHECK(p.start >= last - 1e-4f);
        CHECK(p.end >= p.start);
        last = p.end;
    }
    CHECK(said == "mamaaβɾelapweɾta");
    // Con la boca cerrada se oye menos que con ella abierta.
    const auto& first = *std::find_if(s->phones.begin(), s->phones.end(), [](const auto& p) { return p.sound == U'm'; });
    CHECK(mouthAt(*s, double(first.start)).amount[Mouth::Closed] == 1);

    // Leída como si fuera una grabación, los sonidos aparecen donde estaban.
    const auto found = recorded(s->file, "Mamá, abre la puerta.");
    std::vector<double> errors;
    size_t k = 0;
    for (const auto& p : s->phones) {
        if (p.sound == U' ') continue;
        while (k < found->phones.size() && found->phones[k].sound == U' ') ++k;
        REQUIRE(k < found->phones.size());
        CHECK(found->phones[k].sound == p.sound);
        errors.push_back(std::abs(double(found->phones[k++].start - p.start)));
    }
    std::sort(errors.begin(), errors.end());
    CHECK(errors[errors.size() / 2] < 0.04);
}

TEST_CASE("Los labios se juntan en cada «p», por corta que sea, en algún fotograma", "[sound]") {
    Speech s;
    s.seconds = 1;
    s.loud.assign(100, 0.6f);
    const auto say = [&](char32_t c, float from, float to) { Speech::Phone p; p.sound = c, p.start = from, p.end = to; s.phones.push_back(p); };
    say(U'a', 0.2f, 0.4f), say(U'p', 0.4f, 0.43f), say(U'a', 0.43f, 0.6f);
    for (int offset = 0; offset < 8; ++offset) {
        float most = 0;
        for (double t = 0.25 + offset / 192.0; t < 0.55; t += 1 / 24.0) most = std::max(most, mouthAt(s, t).amount[Mouth::Closed]);
        INFO("desfase " << offset);
        CHECK(most > 0.95f);
    }
}
