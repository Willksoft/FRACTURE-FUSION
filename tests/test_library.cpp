// Descargas y consultas, contra un servidor que solo existe durante la prueba.
#include "cook_helpers.h"

#include "ff/files.h"
#include "ff/library.h"
#include "script/process.h"
#include "sha256.h"
#include "voice/unpack.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cstdlib>
#include <thread>

using namespace ff;
using namespace fftest;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

void setVariable(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

/// Carpeta de datos propia mientras dura la prueba.
struct Data : TempDir {
    std::string before;
    Data() {
        if (const char* old = std::getenv("FF_DATA")) before = old;
        setVariable("FF_DATA", toUtf8(path / "datos"));
    }
    ~Data() { setVariable("FF_DATA", before); }
    size_t files() const {
        size_t n = 0;
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator it(path / "datos", error), end; !error && it != end; it.increment(error)) n += it->is_regular_file();
        return n;
    }
};

std::string hashOf(const std::string& text) {
    Sha256 s;
    s.add(text.data(), text.size());
    return s.finish();
}

constexpr const char* kServer = R"PY(
import http.server, json, os, sys, time
DATA = bytes(range(256)) * 2000
cuts = [0]
class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, status, body, extra={}):
        self.send_response(status)
        for k, v in extra.items(): self.send_header(k, v)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def do_POST(self):
        body = self.rfile.read(int(self.headers['Content-Length']))
        seen = ''
        if os.path.isdir('/proc'):
            for p in os.listdir('/proc'):
                try: seen += open('/proc/%s/cmdline' % p, errors='replace').read()
                except OSError: pass
        self.send(401 if self.path == '/no' else 200, json.dumps({
            'clave': self.headers.get('X-Clave'), 'largo': len(body), 'igual': body == b'{"a": "\xc3\xb1 \\" | \\n"}' + b'x' * 300000,
            'a la vista': 'secreto' in seen or 'xxxx' in seen}).encode())
    def do_GET(self):
        if self.path == '/lento':
            self.send_response(200); self.send_header('Content-Length', '100000000'); self.end_headers()
            try:
                for _ in range(200): self.wfile.write(b'z' * 1000); self.wfile.flush(); time.sleep(0.05)
            except OSError: pass
        elif self.path == '/datos': self.send(200, DATA)
        elif self.path == '/corta':
            start = int(self.headers.get('Range', 'bytes=0-')[6:].split('-')[0])
            self.send_response(206 if start else 200)
            if start: self.send_header('Content-Range', 'bytes %d-%d/%d' % (start, len(DATA) - 1, len(DATA)))
            self.send_header('Content-Length', str(len(DATA) - start)); self.end_headers()
            cuts[0] += 1
            self.wfile.write(DATA[start:start + (200000 if cuts[0] < 3 else len(DATA))])
            self.close_connection = True
        elif self.path == '/otro': self.send(302, b'', {'Location': '/datos'})
        else: self.send(404, b'nada | por aqui')
s = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
sys.stdout.write('%08d' % s.server_address[1]); sys.stdout.flush()
s.serve_forever()
)PY";

struct Server {
    TempDir dir;
    std::unique_ptr<script::Process> process;
    std::string at;
    Server() {
        const auto file = dir.write("servidor.py", kServer);
        for (const char* name : {"python3", "python"})
            for (const auto& program : script::findPrograms(name)) {
                process = script::Process::start(program, {"-u", toUtf8(file)});
                char port[9] = {};
                if (process && process->read(port, 8)) {
                    at = "http://127.0.0.1:" + std::to_string(std::atoi(port));
                    return;
                }
            }
    }
};

std::string bytes() {
    std::string out;
    for (int k = 0; k < 2000; ++k)
        for (int i = 0; i < 256; ++i) out += char(uint8_t(i));
    return out;
}

}  // namespace

TEST_CASE("sha-256: valores conocidos, también por partes", "[library]") {
    CHECK(hashOf("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hashOf("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hashOf(std::string(1'000'000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    for (size_t cut : {1u, 55u, 56u, 63u, 64u, 65u, 119u, 120u}) {
        const std::string text(200, 'q');
        Sha256 s;
        s.add(text.data(), cut);
        s.add(text.data() + cut, text.size() - cut);
        CHECK(s.finish() == hashOf(text));
    }
}

TEST_CASE("biblioteca: un archivo local se copia, se comprueba y no se vuelve a pedir", "[library]") {
    if (script::findPrograms("curl").empty()) SKIP("no está curl");
    Data data;
    const std::string content = "contenido de prueba con tilde: ñ";
    const auto source = data.write("origen.txt", content);
    const std::string url = std::string("file://") + (toUtf8(source).starts_with("/") ? "" : "/") + toUtf8(source);
    library::Item item{url, hashOf(content), "a/b/copia.txt", int64_t(content.size())};
    CHECK_FALSE(library::have(item));
    std::vector<double> seen;
    library::fetch({item}, [&](double p) { seen.push_back(p); });
    CHECK(library::have(item));
    CHECK(seen.back() == 1);
    CHECK(std::is_sorted(seen.begin(), seen.end()));
    CHECK(readFile(library::folder() / "a/b/copia.txt") == content);
    std::filesystem::remove(source);
    CHECK_NOTHROW(library::fetch({item}));  // ya lo tiene

    // Con otro contenido del mismo tamaño deja de valer.
    std::string other = content;
    other[0] = 'C';
    // El reloj de los archivos va a saltos: dos escrituras seguidas pueden tener la misma fecha.
    const auto copy = library::folder() / "a/b/copia.txt";
    const auto time = std::filesystem::last_write_time(copy);
    std::filesystem::remove(copy);
    writeFileSafely(copy, other);
    std::filesystem::last_write_time(copy, time);
    CHECK_FALSE(library::have(item));
}

TEST_CASE("biblioteca: no escribe fuera de su carpeta", "[library]") {
    Data data;
    for (const char* place : {"../fuera.txt", "a/../../fuera.txt", "/tmp/fuera.txt", ""})
        CHECK_THROWS(library::have({"file:///nada", "", place, 1}));
}

TEST_CASE("biblioteca: lo que no coincide no se guarda", "[library]") {
    if (script::findPrograms("curl").empty()) SKIP("no está curl");
    Data data;
    const auto source = data.write("origen.txt", "otra cosa");
    const std::string url = std::string("file://") + (toUtf8(source).starts_with("/") ? "" : "/") + toUtf8(source);
    CHECK_THROWS_MATCHES(library::fetch({{url, hashOf("lo esperado"), "x.txt", 9}}), std::runtime_error, MessageMatches(ContainsSubstring("no es lo que se esperaba")));
    CHECK_THROWS(library::fetch({{url, hashOf("lo esperado"), "x.txt", 3}}));  // más grande de lo que dice
    CHECK(data.files() == 0);
}

TEST_CASE("biblioteca: servidor de verdad", "[library]") {
    if (script::findPrograms("curl").empty()) SKIP("no está curl");
    Server server;
    if (server.at.empty()) SKIP("no está Python");
    Data data;
    const std::string content = bytes();

    SECTION("la respuesta trae el estado y el cuerpo, también si dice que no") {
        const std::string body = "{\"a\": \"ñ \\\" | \\n\"}" + std::string(300000, 'x');
        auto r = library::ask({server.at + "/si", {"X-Clave: secreto \"con\" \\barra"}, body});
        CHECK(r.status == 200);
        CHECK_THAT(r.body, ContainsSubstring("\"igual\": true") && ContainsSubstring("\"a la vista\": false") && ContainsSubstring(R"(secreto \"con\" \\barra)"));
        r = library::ask({server.at + "/no", {}, body});
        CHECK(r.status == 401);
        CHECK_THAT(r.body, ContainsSubstring("largo"));
        r = library::ask({server.at + "/nada", {}, {}});
        CHECK(r.status == 404);
        CHECK(r.body == "nada | por aqui");
        CHECK_THROWS(library::ask({server.at + "/si", {"Uno: 1\nurl = otra"}, {}}));
    }
    SECTION("si se corta, sigue por donde iba") {
        library::fetch({{server.at + "/corta", hashOf(content), "c.bin", int64_t(content.size())}});
        CHECK(readFile(library::folder() / "c.bin") == content);
        CHECK(data.files() == 1);
    }
    SECTION("sigue las redirecciones, y si no existe lo dice") {
        library::fetch({{server.at + "/otro", hashOf(content), "o.bin", 0}});
        CHECK(readFile(library::folder() / "o.bin").size() == content.size());
        CHECK_THROWS_MATCHES(library::fetch({{server.at + "/nada", hashOf(""), "n.bin", 5}}), std::runtime_error, MessageMatches(ContainsSubstring("Ya no está en internet")));
        CHECK(data.files() == 1);
    }
    SECTION("al interrumpirla no queda nada") {
        std::stop_source source;
        const auto start = std::chrono::steady_clock::now();
        std::jthread stopper([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            source.request_stop();
        });
        CHECK_THROWS_MATCHES(library::fetch({{server.at + "/lento", hashOf(""), "l.bin", 100'000'000}}, {}, source.get_token()), std::runtime_error, MessageMatches(ContainsSubstring("interrumpido")));
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
        CHECK(data.files() == 0);
    }
}

TEST_CASE("biblioteca: sin conexión o sin curl, un mensaje claro", "[library]") {
    if (script::findPrograms("curl").empty()) SKIP("no está curl");
    Data data;
    // El puerto 9 de este equipo no contesta.
    CHECK_THROWS_MATCHES(library::ask({"http://127.0.0.1:9/", {}, {}, 5}), std::runtime_error, MessageMatches(ContainsSubstring("No se puede conectar con 127.0.0.1")));
    const char* old = std::getenv("PATH");
    const std::string path = old ? old : "";
    setVariable("PATH", toUtf8(data.path));
    CHECK_THROWS_MATCHES(library::ask({"http://127.0.0.1:9/", {}, {}, 5}), std::runtime_error, MessageMatches(ContainsSubstring("curl")));
    setVariable("PATH", path);
}

TEST_CASE("paquetes: saca un archivo de un tgz, y uno roto no hace daño", "[library]") {
    // tar con «carpeta/uno.txt» y «carpeta/lib.so», comprimido.
    const std::string tgz = readFile(std::filesystem::path(FF_TEST_DATA) / "paquete.tgz"), zip = readFile(std::filesystem::path(FF_TEST_DATA) / "paquete.zip");
    CHECK(voice::unpackOne(tgz, "/lib.so") == std::string(3000, 'b'));
    CHECK(voice::unpackOne(zip, "/lib.so") == std::string(3000, 'b'));
    CHECK_THROWS(voice::unpackOne(tgz, "/otro.so"));
    CHECK_THROWS(voice::unpackOne(zip, "/otro.so"));
    for (const std::string& good : {tgz, zip})
        for (size_t cut = 0; cut < good.size(); cut += 7) CHECK_THROWS(voice::unpackOne(good.substr(0, cut), "/lib.so"));
}
