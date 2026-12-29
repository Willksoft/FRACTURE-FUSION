#include "ff/library.h"

#include "ff/files.h"
#include "script/process.h"
#include "sha256.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <thread>

namespace ff::library {
namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
fs::path fromEnvironment(const wchar_t* name) {
    const wchar_t* value = _wgetenv(name);
    return value ? fs::path(value) : fs::path();
}
#else
fs::path fromEnvironment(const char* name) {
    const char* value = std::getenv(name);
    return value ? fs::path(value) : fs::path();
}
#endif

fs::path placeOf(const Item& item) {
    // Las listas de cosas que descargar pueden venir de internet: que no escriban en otra parte.
    const bool inside = !item.place.empty() && !item.place.is_absolute() && !item.place.has_root_name() && !item.place.has_root_directory() &&
                        std::none_of(item.place.begin(), item.place.end(), [](const fs::path& part) { return part == ".."; });
    if (!inside) throw std::runtime_error("No se puede guardar en «" + toUtf8(item.place) + "»");
    return folder() / item.place;
}

std::string lower(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return text;
}

std::string hashOf(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    Sha256 sum;
    std::vector<char> part(1 << 18);
    while (file) {
        file.read(part.data(), std::streamsize(part.size()));
        sum.add(part.data(), size_t(file.gcount()));
    }
    return sum.finish();
}

/// Valor de la configuración de curl. Las comillas y las barras llevan una barra delante.
std::string inQuotes(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        // Un salto de línea en una dirección o una cabecera añadiría opciones o cabeceras.
        if (c == '\n' || c == '\r' || c == '\0') throw std::runtime_error("La dirección o las cabeceras tienen un salto de línea");
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

struct Failure {
    int code;
    std::string message;
    bool passing;  ///< Puede ir bien si se repite.
};

Failure failureOf(int code, const std::string& url) {
    size_t from = url.find("://");
    from = from == std::string::npos ? 0 : from + 3;
    const std::string host = url.substr(from, url.find_first_of("/?#", from) - from), where = host.empty() ? "el archivo" : host.substr(host.rfind('@') + 1);
    switch (code) {
        case 3: case 1: return {code, "La dirección «" + where + "» no es válida", false};
        case 5: return {code, "No se encuentra el proxy de la red", false};
        case 6: return {code, "No se encuentra " + where + ". Comprueba la conexión a internet", true};
        case 7: return {code, "No se puede conectar con " + where + ". Comprueba la conexión a internet o, si es un programa de este equipo, que esté en marcha", true};
        case 28: return {code, where + " tarda demasiado en responder", true};
        case 35: case 51: case 58: case 60: case 77: return {code, "No se puede establecer una conexión segura con " + where + ". Comprueba la fecha y la hora del equipo", code == 35};
        case 37: return {code, "No se puede leer el archivo «" + url + "»", false};
        case 18: case 52: case 55: case 56: case 92: return {code, "Se ha cortado la conexión con " + where, true};
        default: return {code, "No se ha podido hablar con " + where + " (curl, error " + std::to_string(code) + ")", false};
    }
}

/// Dirección de este mismo equipo, como la de Ollama: ahí nunca se llega por un proxy.
bool local(const std::string& url) {
    const size_t from = url.find("://");
    if (from == std::string::npos) return false;
    const std::string host = url.substr(from + 3, url.find_first_of(":/?#", from + 3) - from - 3);
    return host == "localhost" || host.starts_with("127.") || url.compare(from + 3, 5, "[::1]") == 0;
}

/// curl en marcha. Lo delicado va por su entrada, que no ve nadie más.
std::unique_ptr<script::Process> launch(const std::string& url, const std::string& more, std::vector<std::string> arguments) {
    const std::string configuration = "url = " + inQuotes(url) + "\n" + (local(url) ? "noproxy = \"*\"\n" : "") + more;
    // Sin leer el archivo de opciones de la persona, que podría cambiar lo que devuelve.
    arguments.insert(arguments.begin(), {"-q", "--silent", "--config", "-"});
    for (const auto& program : script::findPrograms("curl"))
        if (auto process = script::Process::start(program, arguments)) {
            process->write(configuration.data(), configuration.size());
            process->closeInput();
            return process;
        }
    throw std::runtime_error("Hace falta el programa curl para usar internet. Windows 10 y 11 y macOS lo traen; en Linux se instala con el gestor de paquetes");
}

/// Archivo que solo puede leer quien usa el programa y que se borra al terminar.
struct Private {
    fs::path path;
    explicit Private(std::string_view content) {
        std::random_device random;
        path = fs::temp_directory_path() / ("ffusion-" + std::to_string(random()) + std::to_string(random()));
        std::ofstream file(path, std::ios::binary);
        std::error_code error;
        fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, error);
        if (!file || error) throw std::runtime_error("No se puede escribir en la carpeta de archivos temporales");
        file.write(content.data(), std::streamsize(content.size()));
        file.close();
        if (!file) throw std::runtime_error("No queda sitio en la carpeta de archivos temporales");
    }
    ~Private() {
        std::error_code ignored;
        fs::remove(path, ignored);
    }
    Private(const Private&) = delete;
    Private& operator=(const Private&) = delete;
};

constexpr const char* kStopped = "Se ha interrumpido la descarga";

void download(const Item& item, const std::function<void(int64_t)>& progress, std::stop_token stop) {
    const fs::path place = placeOf(item);
    std::error_code error;
    fs::create_directories(place.parent_path(), error);
    if (error) throw std::runtime_error("No se puede escribir en " + toUtf8(place.parent_path()));
    if (const auto space = fs::space(place.parent_path(), error); !error && item.bytes > 0 && space.available < uint64_t(item.bytes) + (1 << 20))
        throw std::runtime_error("No hay sitio en el disco: hacen falta " + std::to_string(item.bytes / 1'000'000 + 1) + " MB");

    std::vector<char> part(1 << 16);
    for (int attempt = 1;; ++attempt) {
        FileWriter file(place);
        Sha256 sum;
        std::optional<Failure> failure;
        // Si se corta, se sigue por donde iba.
        for (int cuts = 0; cuts < 5; ++cuts) {
            const uint64_t from = file.size();
            const auto process = launch(item.url, {}, {"--globoff", "--location", "--fail", "--proto", "=https,http,file", "--connect-timeout", "20", "--speed-limit", "500",
                                                                             "--speed-time", "45", "--continue-at", std::to_string(from)});
            const std::stop_callback onStop(stop, [&] { process->kill(); });
            bool tooMuch = false;
            while (const size_t count = process->readSome(part.data(), part.size())) {
                tooMuch = item.bytes > 0 && file.size() + count > uint64_t(item.bytes);
                if (tooMuch || stop.stop_requested()) break;
                file.write({part.data(), count});
                sum.add(part.data(), count);
                progress(int64_t(file.size()));
            }
            if (stop.stop_requested()) throw std::runtime_error(kStopped);
            if (tooMuch || (item.bytes > 0 && file.size() == uint64_t(item.bytes))) {
                failure.reset();
                break;
            }
            const int code = process->wait();
            if (stop.stop_requested()) throw std::runtime_error(kStopped);
            if (code == 0) {
                failure.reset();
                break;
            }
            failure = code == 22 ? Failure{22, "Ya no está en internet o no se puede descargar: " + item.url, false}
                    : code == 33 || code == 36 ? Failure{code, "La descarga se ha cortado", false} : failureOf(code, item.url);
            if (!failure->passing) break;
            if (file.size() > from) cuts = 0;  // va avanzando
            else if (cuts < 4)
                for (int k = 0; k < 10 * cuts && !stop.stop_requested(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        const bool restart = failure && (failure->code == 33 || failure->code == 36) && file.size() > 0;  // el servidor no sabe seguir por la mitad
        if (failure && !restart) throw std::runtime_error(failure->message);
        if (!restart && sum.finish() == lower(item.sha256)) {
            file.commit();
            return;
        }
        if (attempt == 2) throw std::runtime_error("Lo que se ha descargado de " + item.url + " no es lo que se esperaba. No se ha guardado");
    }
}

}  // namespace

fs::path folder() {
#ifdef _WIN32
    if (const auto own = fromEnvironment(L"FF_DATA"); !own.empty()) return own;
    if (const auto local = fromEnvironment(L"LOCALAPPDATA"); !local.empty()) return local / "FRACTURE FUSION";
    return fs::temp_directory_path() / "FRACTURE FUSION";
#else
    if (const auto own = fromEnvironment("FF_DATA"); !own.empty()) return own;
    const auto home = fromEnvironment("HOME");
#ifdef __APPLE__
    if (!home.empty()) return home / "Library/Application Support/FRACTURE FUSION";
#else
    if (const auto data = fromEnvironment("XDG_DATA_HOME"); data.is_absolute()) return data / "fracture-fusion";
    if (!home.empty()) return home / ".local/share/fracture-fusion";
#endif
    return fs::temp_directory_path() / "fracture-fusion";
#endif
}

bool have(const Item& item) {
    const fs::path place = placeOf(item);
    std::error_code error;
    const auto size = fs::file_size(place, error);
    if (error || (item.bytes > 0 && size != uint64_t(item.bytes))) return false;
    const auto time = fs::last_write_time(place, error);
    if (error) return false;
    // Comprobar cien megas cuesta casi medio segundo: basta con una vez, mientras no cambie.
    struct Known {
        uintmax_t size;
        std::filesystem::file_time_type time;
        std::string hash;
    };
    static std::mutex one;
    static std::map<fs::path, Known> known;
    const std::lock_guard lock(one);
    const auto it = known.find(place);
    if (it != known.end() && it->second.size == size && it->second.time == time) return it->second.hash == lower(item.sha256);
    const std::string hash = hashOf(place);
    // Recién escrito, podría volver a cambiar sin que se note en la fecha, que en algunos sistemas va a saltos.
    if (fs::file_time_type::clock::now() - time > std::chrono::seconds(3)) known.insert_or_assign(place, Known{size, time, hash});
    return hash == lower(item.sha256);
}

void fetch(const std::vector<Item>& items, const std::function<void(double)>& progress, std::stop_token stop) {
    // De una en una: dos partes del programa pueden pedir lo mismo a la vez.
    static std::timed_mutex one;
    std::unique_lock lock(one, std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(50)))
        if (stop.stop_requested()) throw std::runtime_error(kStopped);

    std::vector<const Item*> missing;
    int64_t total = 0, done = 0;
    const auto weight = [](const Item& item) { return std::max<int64_t>(item.bytes, 100'000); };
    for (const Item& item : items)
        if (!have(item)) {
            missing.push_back(&item);
            total += weight(item);
        }
    for (const Item* item : missing) {
        if (stop.stop_requested()) throw std::runtime_error(kStopped);
        download(*item, [&](int64_t bytes) {
            if (progress) progress(std::min(1., double(done + std::min(bytes, weight(*item))) / double(total)));
        }, stop);
        done += weight(*item);
    }
    if (progress) progress(1);
}

Response ask(const Request& request, std::stop_token stop) {
    std::string configuration;
    for (const std::string& header : request.headers) configuration += "header = " + inQuotes(header) + "\n";
    // Sin esto, con cuerpos de más de un kilobyte algunos servidores tardan un segundo en contestar.
    if (!request.body.empty()) configuration += "header = \"Expect:\"\n";
    std::vector<std::string> arguments{"--globoff", "--proto", "=https,http,file", "--connect-timeout", "20", "--max-time", std::to_string(std::max(1, request.seconds)),
                                       "--write-out", "|%{http_code}"};
    // Con cabeceras puede ir una clave, y no debe acabar en otra dirección.
    if (request.headers.empty() && request.body.empty()) arguments.insert(arguments.end(), {"--location"});
    std::optional<Private> body;
    if (!request.body.empty()) {
        body.emplace(request.body);
        arguments.insert(arguments.end(), {"--data-binary", "@" + toUtf8(body->path)});
    }
    const auto process = launch(request.url, configuration, arguments);
    const std::stop_callback onStop(stop, [&] { process->kill(); });
    std::string out;
    std::vector<char> part(1 << 16);
    while (const size_t count = process->readSome(part.data(), part.size())) {
        out.append(part.data(), count);
        if (out.size() > (size_t(1) << 30)) throw std::runtime_error("La respuesta es demasiado grande");
    }
    const int code = process->wait();
    if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido la consulta");
    if (code != 0) throw std::runtime_error(failureOf(code, request.url).message);
    const size_t mark = out.rfind('|');
    if (mark == std::string::npos) throw std::runtime_error(failureOf(56, request.url).message);
    Response response;
    response.status = std::atoi(out.c_str() + mark + 1);
    out.resize(mark);
    response.body = std::move(out);
    return response;
}

}  // namespace ff::library
