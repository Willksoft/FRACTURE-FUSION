#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace ff::library {

/// Carpeta de datos de quien usa el programa. Se puede cambiar con FF_DATA.
std::filesystem::path folder();

/// Archivo que se descarga una vez. Nunca se usa si no coincide su SHA-256.
struct Item {
    std::string url;
    std::string sha256;
    std::filesystem::path place;  ///< Dentro de folder().
    int64_t bytes = 0;
};

bool have(const Item& item);

/// Descarga lo que falte. `progress` recibe de 0 a 1. Lanza std::runtime_error con
/// un mensaje para la persona; si se interrumpe o falla, no deja nada a medias.
void fetch(const std::vector<Item>& items, const std::function<void(double)>& progress = {}, std::stop_token stop = {});

/// Pide una dirección de internet y devuelve la respuesta. Usa el programa curl,
/// que traen Windows, macOS y Linux. Las cabeceras y el cuerpo no salen en la lista
/// de procesos. Lanza std::runtime_error.
struct Request {
    std::string url;
    std::vector<std::string> headers;
    std::string body;  ///< Si no está vacío, es un POST.
    int seconds = 120;
};
struct Response {
    int status = 0;
    std::string body;
};
Response ask(const Request& request, std::stop_token stop = {});

}  // namespace ff::library
