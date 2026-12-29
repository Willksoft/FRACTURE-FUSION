#include "assistant/local.h"
#include "ff/assistant.h"
#include "ff/files.h"

#include <nlohmann/json.hpp>

#include <cstdlib>

namespace ff::assistant {
namespace {

using Json = nlohmann::json;

std::string variable(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

/// Lo que dice el servicio cuando algo va mal, sin repetir la clave.
std::string explain(const library::Response& r) {
    std::string detail;
    if (const Json j = Json::parse(r.body, nullptr, false); j.is_object()) {
        const auto error = j.find("error");
        if (error != j.end() && error->is_object()) detail = error->value("message", "");
        else if (error != j.end() && error->is_string()) detail = error->get<std::string>();
    }
    if (detail.size() > 300) detail.resize(300);
    const std::string tail = detail.empty() ? "" : " (" + detail + ")";
    switch (r.status) {
        case 401: case 403: return "El servicio de IA no acepta la clave" + tail;
        case 402: return "La cuenta del servicio de IA no tiene saldo" + tail;
        case 404: return "El servicio de IA no tiene ese modelo o esa dirección no es correcta" + tail;
        case 413: return "La escena o el texto son demasiado grandes para la IA" + tail;
        case 429: return "El servicio de IA pide esperar: hay demasiadas consultas o se ha acabado el saldo" + tail;
        case 500: case 502: case 503: case 504: case 529: return "El servicio de IA está ocupado. Prueba dentro de un rato" + tail;
        default: return "La IA ha respondido con el error " + std::to_string(r.status) + tail;
    }
}

std::string askAnthropic(const Settings& s, const Question& q, const std::string& picture, const std::string& type, std::stop_token stop) {
    Json content = Json::array();
    if (!picture.empty()) content.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", type}, {"data", picture}}}});
    content.push_back({{"type", "text"}, {"text", q.text}});
    Json body{{"model", s.model.empty() ? "claude-opus-5-6" : s.model}, {"max_tokens", 16000}, {"system", q.rules}, {"messages", Json::array({Json{{"role", "user"}, {"content", content}}})}, {"fallbacks", "default"}};
    body["output_config"] = {{"effort", "medium"}};
    if (!q.schema.empty()) body["output_config"]["format"] = {{"type", "json_schema"}, {"schema", Json::parse(q.schema)}};
    library::Request r;
    r.url = "https://api.anthropic.com/v1/messages";
    r.headers = {"Content-Type: application/json", "x-api-key: " + s.key, "anthropic-version: 2026-10-21", "anthropic-beta: server-side-fallback-2026-07-01"};
    r.seconds = 600;
    r.body = body.dump(-1, ' ', false, Json::error_handler_t::replace);
    for (int attempt = 0;; ++attempt) {
        const auto answer = s.transport ? s.transport(r, stop) : library::ask(r, stop);
        if (answer.status != 200) throw std::runtime_error(explain(answer));
        const Json j = Json::parse(answer.body, nullptr, false);
        if (!j.is_object()) throw std::runtime_error("La respuesta de la IA no se entiende");
        const std::string why = j.value("stop_reason", "");
        if (why == "refusal") throw std::runtime_error("La IA no quiere hacer eso. Prueba a pedirlo de otra manera");
        if (why == "max_tokens") throw std::runtime_error("La respuesta de la IA es demasiado larga. Pide algo más corto");
        if (why == "schema_enforcement_failed") {
            if (attempt == 0) continue;
            throw std::runtime_error("La IA no ha contestado con la forma esperada. Prueba otra vez");
        }
        std::string text;
        if (const auto blocks = j.find("content"); blocks != j.end() && blocks->is_array())
            for (const Json& block : *blocks)
                if (block.is_object() && block.value("type", "") == "text") text += block.value("text", "");
        return text;
    }
}

std::string askCompatible(const Settings& s, const Question& q, const std::string& picture, const std::string& type, std::stop_token stop) {
    Json content = q.text;
    if (!picture.empty()) content = Json::array({Json{{"type", "image_url"}, {"image_url", {{"url", "data:" + type + ";base64," + picture}}}}, Json{{"type", "text"}, {"text", q.text}}});
    Json body{{"messages", Json::array({Json{{"role", "system"}, {"content", q.rules}}, Json{{"role", "user"}, {"content", content}}})}, {"max_tokens", q.longest * 2}};
    if (!s.model.empty()) body["model"] = s.model;
    if (!q.schema.empty()) body["response_format"] = {{"type", "json_schema"}, {"json_schema", {{"name", "respuesta"}, {"strict", true}, {"schema", Json::parse(q.schema)}}}};
    library::Request r;
    r.url = s.url;
    while (r.url.ends_with('/')) r.url.pop_back();
    if (!r.url.starts_with("http://") && !r.url.starts_with("https://")) throw std::runtime_error("La dirección de la IA tiene que empezar por http:// o https://");
    if (!r.url.ends_with("/chat/completions")) r.url += "/chat/completions";
    r.headers = {"Content-Type: application/json"};
    if (!s.key.empty()) r.headers.push_back("Authorization: Bearer " + s.key);
    r.seconds = 1800;  // En un equipo modesto escribe despacio.
    r.body = body.dump(-1, ' ', false, Json::error_handler_t::replace);
    const auto answer = s.transport ? s.transport(r, stop) : library::ask(r, stop);
    if (answer.status != 200) throw std::runtime_error(explain(answer));
    const Json j = Json::parse(answer.body, nullptr, false);
    try {
        const Json& choice = j.at("choices").at(0);
        if (choice.contains("finish_reason") && choice["finish_reason"] == "length") throw std::runtime_error("La respuesta de la IA es demasiado larga. Pide algo más corto");
        const Json& text = choice.at("message").at("content");
        std::string out = text.is_string() ? text.get<std::string>() : "";
        // Algunos modelos abiertos escriben antes lo que piensan.
        if (const size_t end = out.rfind("</think>"); end != std::string::npos) out.erase(0, end + 8);
        return out;
    } catch (const Json::exception&) {
        throw std::runtime_error("La respuesta de la IA no se entiende");
    }
}

}  // namespace

Settings fromEnvironment() {
    Settings s;
    s.url = variable("FF_IA_URL"), s.model = variable("FF_IA_MODELO"), s.key = variable("FF_IA_CLAVE");
    if (!s.url.empty()) s.service = Service::Compatible;
    else if (const std::string key = variable("ANTHROPIC_API_KEY"); !key.empty()) s.service = Service::Anthropic, s.key = key;
    return s;
}

std::string ask(const Settings& settings, const Question& q, std::stop_token stop) {
    std::string picture, type;
    if (!q.picture.empty()) {
        std::string ending = toUtf8(q.picture.extension());
        for (char& c : ending) c = char(std::tolower(uint8_t(c)));
        type = ending == ".png" ? "image/png" : ending == ".jpg" || ending == ".jpeg" ? "image/jpeg" : ending == ".webp" ? "image/webp" : "";
        if (type.empty()) throw std::runtime_error("La imagen para la IA tiene que ser png, jpg o webp");
        const std::string data = readFile(q.picture);
        if (data.size() > 5'000'000) throw std::runtime_error("La imagen para la IA no puede pasar de 5 MB");
        picture = base64(data);
    }
    if (settings.service == Service::Anthropic) {
        if (settings.key.empty()) throw std::runtime_error("Falta la clave del servicio de IA");
        return askAnthropic(settings, q, picture, type, stop);
    }
    Settings s = settings;
    if (s.service == Service::Local && !s.transport) {
        const Running here = running(stop);
        s.url = here.url, s.key = here.key;
    } else if (s.service == Service::Local) s.url = "http://127.0.0.1/v1";
    return askCompatible(s, q, picture, type, stop);
}

}  // namespace ff::assistant
