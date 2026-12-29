// Luces, materiales y muebles de Poly Haven (https://polyhaven.com), de dominio
// público (CC0). La lista que va dentro del programa evita preguntar en internet
// para elegir; descargar siempre lo pide la persona.
#include "ff/library.h"

#include "ff/files.h"
#include "ff/image.h"
#include "md5.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <random>
#include <stdexcept>

namespace ff::library {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr const char* kStrange = "La respuesta de Poly Haven no se entiende. Puede que haya cambiado: prueba con otro o busca una versión nueva del programa";

/// Identificadores y nombres de archivo vienen de fuera: no deben poder salir de la carpeta.
bool safeName(const std::string& name) {
    return !name.empty() && name.size() <= 100 && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    }) && name.find("..") == std::string::npos;
}
bool safePath(const std::string& path) {
    for (size_t at = 0;;) {
        const size_t slash = path.find('/', at);
        if (!safeName(path.substr(at, slash - at))) return false;
        if (slash == std::string::npos) return true;
        at = slash + 1;
    }
}

fs::path placeOf(const std::string& kind, const std::string& id) { return folder() / "polyhaven" / kind / id; }

fs::path mainFile(const std::string& kind, const std::string& id) {
    return placeOf(kind, id) / (kind == "luz" ? id + ".hdr" : kind == "material" ? std::string("color.jpg") : id + ".gltf");
}

std::string get(const std::string& url, std::stop_token stop) {
    Request request;
    request.url = url;
    request.headers = {"User-Agent: FractureFusion"};
    request.seconds = 900;
    const Response r = ask(request, stop);
    if (r.status == 404 || r.status == 400) throw std::runtime_error("En Poly Haven no hay nada que se llame así");
    if (r.status != 200) throw std::runtime_error("Poly Haven no responde bien (" + std::to_string(r.status) + "). Prueba dentro de un rato");
    return r.body;
}

struct Wanted {
    std::string url, md5, place;
    size_t bytes = 0;
};

Wanted wanted(const Json& file, const std::string& place) {
    Wanted w{file.at("url").get<std::string>(), file.at("md5").get<std::string>(), place, file.at("size").get<size_t>()};
    if (!w.url.starts_with("https://dl.polyhaven.org/") || !safePath(place)) throw std::runtime_error(kStrange);
    return w;
}

std::string bytesOf(const Wanted& w, std::stop_token stop) {
    for (int attempt = 0;; ++attempt) {
        std::string bytes = get(w.url, stop);
        if (bytes.size() == w.bytes && md5(bytes) == w.md5) return bytes;
        if (attempt == 1) throw std::runtime_error("La descarga ha llegado dañada dos veces. No se ha guardado nada");
    }
}

/// Las hojas de Poly Haven traen el recorte en una imagen aparte, que su GLTF no
/// nombra. Aquí se junta con el color, que es como la lee el programa.
void joinCutouts(const Json& files, Json& doc, const fs::path& to, std::stop_token stop) {
    if (!doc.contains("materials") || !doc.contains("images") || !doc.contains("textures")) return;
    std::map<size_t, bool> done;
    for (Json& m : doc["materials"]) {
        const std::string mode = m.value("alphaMode", "OPAQUE"), name = m.value("name", "");
        if (mode == "OPAQUE") continue;
        Json& looks = m["pbrMetallicRoughness"];
        if (mode == "BLEND" && name.find("glass") != std::string::npos) {
            // Cristales de cuadros y relojes: casi no se ven.
            looks.erase("baseColorTexture");
            looks["baseColorFactor"] = {1, 1, 1, 0.06};
            continue;
        }
        if (!looks.contains("baseColorTexture")) continue;
        const size_t image = doc["textures"].at(looks["baseColorTexture"].at("index").get<size_t>()).at("source").get<size_t>();
        if (done[image]) continue;
        done[image] = true;
        const std::string color = doc["images"].at(image).at("uri").get<std::string>();
        if (!safePath(color)) throw std::runtime_error(kStrange);
        // Con varias partes, la imagen de color y la del recorte comparten nombre: «leaves_diff» y «leaves_alpha».
        const Json* cut = nullptr;
        for (const auto& [key, value] : files.items()) {
            std::string low = key;
            std::transform(low.begin(), low.end(), low.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; });
            const size_t at = std::min(low.find("alpha"), low.find("opacity"));
            if (at == std::string::npos || !value.contains("1k") || !value["1k"].contains("png")) continue;
            const std::string part = low.substr(0, at);
            if (part.empty() ? cut == nullptr : color.find(part + "diff") != std::string::npos) cut = &value["1k"]["png"];
        }
        if (!cut) continue;
        const Image shape = decodeImage(bytesOf(wanted(*cut, "recorte.png"), stop), name);
        const fs::path source = to / fromUtf8(color);
        Image joined = loadImage(source);
        for (int y = 0; y < joined.height; ++y)
            for (int x = 0; x < joined.width; ++x)
                joined.rgba[size_t(4 * (y * joined.width + x) + 3)] = shape.pixel(x * shape.width / joined.width, y * shape.height / joined.height)[0];
        const std::string name2 = color.substr(0, color.rfind('.')) + "_recorte.png";
        savePng(joined, to / fromUtf8(name2));
        std::error_code ignored;
        fs::remove(source, ignored);
        doc["images"][image]["uri"] = name2;
        doc["images"][image].erase("mimeType");
    }
}

/// La primera de esas imágenes que haya.
const Json* pick(const Json& files, std::initializer_list<const char*> names, const char* size) {
    for (const char* name : names)
        if (files.contains(name) && files[name].contains(size) && files[name][size].contains("jpg")) return &files[name][size]["jpg"];
    return nullptr;
}

}  // namespace

const std::vector<Asset>& catalog() {
    static const std::vector<Asset> all{
#include "polyhaven_catalog.inc"
    };
    return all;
}

fs::path installed(const std::string& kind, const std::string& id) {
    if (!safeName(id) || (kind != "luz" && kind != "material" && kind != "mueble")) return {};
    std::error_code error;
    // `origen.json` se escribe lo último: sin él, la carpeta no está completa.
    const fs::path file = mainFile(kind, id);
    return fs::is_regular_file(file, error) && fs::is_regular_file(placeOf(kind, id) / "origen.json", error) ? file : fs::path();
}

void install(const std::string& kind, const std::string& id, const std::function<void(double)>& progress, std::stop_token stop) {
    if (kind != "luz" && kind != "material" && kind != "mueble") throw std::runtime_error("Se pueden descargar luces, materiales y muebles: «" + kind + "» no es nada de eso");
    if (!safeName(id)) throw std::runtime_error("«" + id + "» no es un identificador de Poly Haven. Es lo último de su dirección, como «sofa_02» en polyhaven.com/a/sofa_02");
    if (!installed(kind, id).empty()) {
        if (progress) progress(1);
        return;
    }
    const fs::path place = placeOf(kind, id);
    std::error_code error;
    fs::create_directories(place.parent_path(), error);
    if (error) throw std::runtime_error("No se puede escribir en " + toUtf8(place.parent_path()));
    // Se prepara aparte y se cambia de nombre al final, para que nunca quede a medias.
    const fs::path part = place.parent_path() / (id + ".parte" + std::to_string(std::random_device{}() % 1000000));
    struct Cleaner {
        fs::path path;
        ~Cleaner() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleaner{part};
    try {
        const Json files = Json::parse(get("https://api.polyhaven.com/files/" + id, stop)), info = Json::parse(get("https://api.polyhaven.com/info/" + id, stop));
        std::vector<Wanted> list;
        Json doc;
        if (kind == "luz") {
            if (!files.contains("hdri")) throw std::runtime_error("«" + id + "» está en Poly Haven, pero no es una luz");
            list.push_back(wanted(files["hdri"].at("4k").at("hdr"), id + ".hdr"));
        } else if (kind == "material") {
            const Json* color = files.contains("gltf") && !files.contains("fbx") && !files.contains("hdri") ? pick(files, {"Diffuse", "col_01", "col_1", "coll1", "Color"}, "2k") : nullptr;
            if (!color) throw std::runtime_error("«" + id + "» está en Poly Haven, pero no es un material");
            list.push_back(wanted(*color, "color.jpg"));
            if (const Json* f = pick(files, {"Rough"}, "1k")) list.push_back(wanted(*f, "rugosidad.jpg"));
            if (const Json* f = pick(files, {"nor_gl"}, "1k")) list.push_back(wanted(*f, "normales.jpg"));
            if (const Json* f = pick(files, {"Metal"}, "1k")) list.push_back(wanted(*f, "metal.jpg"));
        } else {
            if (!files.contains("fbx") || !files.contains("gltf")) throw std::runtime_error("«" + id + "» está en Poly Haven, pero no es un mueble ni un objeto");
            const Json& main = files["gltf"].at("1k").at("gltf");
            list.push_back(wanted(main, id + ".gltf"));
            for (const auto& [name, file] : main.at("include").items()) list.push_back(wanted(file, name));
        }
        size_t total = 1, ready = 0;
        for (const Wanted& w : list) total += w.bytes;
        for (const Wanted& w : list) {
            const fs::path to = part / fromUtf8(w.place);
            fs::create_directories(to.parent_path(), error);
            const std::string bytes = bytesOf(w, stop);
            if (kind == "mueble" && w.place == id + ".gltf") doc = Json::parse(bytes);
            else writeFileSafely(to, bytes);
            ready += w.bytes;
            if (progress) progress(0.98 * double(ready) / double(total));
        }
        if (kind == "mueble") {
            joinCutouts(files, doc, part, stop);
            writeFileSafely(part / (id + ".gltf"), doc.dump());
        }
        Json origin = {{"id", id}, {"kind", kind}, {"source", "https://polyhaven.com/a/" + id}, {"license", "CC0"}, {"size", {0, 0, 0}}};
        if (info.contains("dimensions") && info["dimensions"].is_array())
            for (size_t k = 0; k < std::min<size_t>(3, info["dimensions"].size()); ++k) origin["size"][k] = info["dimensions"][k].get<double>() / 1000;
        if (info.contains("authors")) origin["authors"] = info["authors"];
        writeFileSafely(part / "origen.json", origin.dump(1));
    } catch (const Json::exception&) {
        throw std::runtime_error(kStrange);
    }
    fs::remove_all(place, error);
    fs::rename(part, place, error);
    if (error && installed(kind, id).empty()) throw std::runtime_error("No se puede escribir en " + toUtf8(place));
    if (progress) progress(1);
}

}  // namespace ff::library
