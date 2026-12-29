#include "assistant/local.h"

#include "ff/assistant.h"
#include "ff/files.h"
#include "script/process.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

namespace ff::assistant {
namespace {

namespace fs = std::filesystem;

// Modelo: Qwen3-VL 4B Instruct (Apache 2.0), que también entiende imágenes. Programa: llama.cpp (MIT).
const library::Item kModel{"https://huggingface.co/Qwen/Qwen3-VL-4B-Instruct-GGUF/resolve/main/Qwen3VL-4B-Instruct-Q4_K_M.gguf", "66358cb18bb6b3b1b6675aa412c7a88ef01d228f481184d13668e5201c730a0a", "ia/qwen3-vl-4b.gguf", 2497281664};
const library::Item kEyes{"https://huggingface.co/Qwen/Qwen3-VL-4B-Instruct-GGUF/resolve/main/mmproj-Qwen3VL-4B-Instruct-Q8_0.gguf", "30ba2c7dd3127a4561b6cba9d13d0f711c91bdb38742e2f56d73c8cb596bd06d", "ia/qwen3-vl-4b-ojos.gguf", 453974304};

#define FF_LLAMA "https://github.com/ggml-org/llama.cpp/releases/download/b8429/llama-b8429-bin-"
std::optional<library::Item> engine() {
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return library::Item{FF_LLAMA "win-cpu-x64.zip", "47518958be4ed16bc096cead00081ef95183d84a6be93d87f45664419b54fb08", "ia/llama-b8429.zip", 37463607};
#elif defined(__APPLE__) && defined(__aarch64__)
    return library::Item{FF_LLAMA "macos-arm64.tar.gz", "8fba1b9885273df1510b6f3aaf1eee71f7cd72c8151a727780c5dae734a2c476", "ia/llama-b8429.tar.gz", 38487859};
#elif defined(__APPLE__)
    return library::Item{FF_LLAMA "macos-x64.tar.gz", "97e2aa9946d886a6e727270fdc47fc5d7875329b98da6001366b4bbd1898fd36", "ia/llama-b8429.tar.gz", 98065629};
#elif defined(__linux__) && defined(__x86_64__)
    return library::Item{FF_LLAMA "ubuntu-x64.tar.gz", "f859206f35b4536b16d621d12587babe6922fb8ddee06fe01c7c3e5bab417519", "ia/llama-b8429.tar.gz", 30355615};
#else
    return {};
#endif
}
#undef FF_LLAMA

fs::path unpacked() { return library::folder() / "ia" / "llama-b8429"; }

/// Los paquetes traen a veces una carpeta dentro.
fs::path serverIn(const fs::path& folder) {
#ifdef _WIN32
    const char* name = "llama-server.exe";
#else
    const char* name = "llama-server";
#endif
    std::error_code error;
    for (const fs::path& at : {folder / name, folder / "llama-b8429" / name})
        if (fs::exists(at, error)) return at;
    return {};
}

struct Server {
    std::mutex busy;
    std::unique_ptr<script::Process> process;
    std::atomic<bool> ended{true};
    std::jthread listener;  ///< Lee lo que escribe el programa; al cerrarse, se entera.
    Running where;

    void close() {
        if (process) process->kill();
        listener = {};
        process.reset();
    }
    ~Server() { close(); }
};
Server& server() {
    static Server s;
    return s;
}

std::string token() {
    std::random_device random;
    std::string out;
    for (int i = 0; i < 6; ++i) out += std::to_string(random());
    return out;
}

bool alive(const Running& r, std::stop_token stop) {
    try {
        // Pide la lista de modelos con la clave: si contesta otro programa, no vale.
        library::Request q;
        q.url = r.url + "/models", q.headers = {"Authorization: Bearer " + r.key}, q.seconds = 5;
        return library::ask(q, stop).status == 200;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace

bool installed() {
    const auto e = engine();
    return e && library::have(kModel) && library::have(kEyes) && !serverIn(unpacked()).empty();
}

int64_t installBytes() {
    const auto e = engine();
    return kModel.bytes + kEyes.bytes + (e ? e->bytes : 0);
}

void install(const std::function<void(double)>& progress, std::stop_token stop) {
    const auto e = engine();
    if (!e) throw std::runtime_error("No hay IA preparada para este tipo de equipo. Se puede usar Ollama o un servicio con clave");
    if (serverIn(unpacked()).empty()) {
        library::fetch({*e}, {}, stop);
        const fs::path package = library::folder() / e->place, half = fs::path(unpacked()) += ".tmp";
        std::error_code error;
        fs::remove_all(half, error);
        fs::create_directories(half);
        // tar viene con Windows 10 y 11, macOS y Linux, y en Windows también abre zip.
        for (const auto& program : script::findPrograms("tar"))
            if (const auto p = script::Process::start(program, {"-xf", toUtf8(package), "-C", toUtf8(half)})) {
                char rest;
                while (p->read(&rest, 1)) {}
                if (!serverIn(half).empty()) break;
            }
        if (serverIn(half).empty()) {
            fs::remove_all(half, error);
            throw std::runtime_error("No se ha podido preparar el programa de la IA: hace falta la orden tar");
        }
        fs::remove_all(unpacked(), error);
        fs::rename(half, unpacked());
        fs::remove(package, error);
    }
    library::fetch({kModel, kEyes}, progress, stop);
}

Running running(std::stop_token stop) {
    Server& s = server();
    std::lock_guard lock(s.busy);
    if (s.process && !s.ended && alive(s.where, stop)) return s.where;
    s.close();
    if (!installed()) throw std::runtime_error("La IA del equipo no está instalada. Se instala una vez desde el panel «Estudio» o con «ffusion-cli download ia»");
    std::random_device random;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const int port = 20000 + int(random() % 20000);
        s.where = {"http://127.0.0.1:" + std::to_string(port) + "/v1", token()};
        // La clave solo sirve para este servidor y mientras dura; evita que lo use una página web.
        const auto keyFile = library::folder() / "ia" / ("clave-" + std::to_string(port));
        writeFileSafely(keyFile, s.where.key);
        std::error_code error;
        fs::permissions(keyFile, fs::perms::owner_read | fs::perms::owner_write, error);
        s.process = script::Process::start(serverIn(unpacked()), {"-m", toUtf8(library::folder() / kModel.place), "--mmproj", toUtf8(library::folder() / kEyes.place), "--host", "127.0.0.1", "--port", std::to_string(port),
                                                                  "--api-key-file", toUtf8(keyFile), "-c", "12288", "-np", "1", "--log-disable", "--no-webui"});
        if (!s.process) break;
        s.ended = false;
        s.listener = std::jthread([&s, p = s.process.get()] {
            char some;
            while (p->read(&some, 1)) {}
            s.ended = true;
        });
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(180);
        while (!s.ended && std::chrono::steady_clock::now() < limit) {
            if (stop.stop_requested()) {
                s.close();
                fs::remove(keyFile, error);
                throw std::runtime_error("Se ha interrumpido la consulta");
            }
            if (alive(s.where, stop)) {
                fs::remove(keyFile, error);
                return s.where;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        s.close();
        fs::remove(keyFile, error);
    }
    throw std::runtime_error("La IA del equipo no arranca. Hacen falta unos 5 GB de memoria libre");
}

}  // namespace ff::assistant
