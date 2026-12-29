#pragma once

#include "ff/math.h"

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

// ---- Luces, materiales y muebles de Poly Haven (polyhaven.com), de dominio público (CC0)

/// Algo de la lista que va dentro del programa, para elegir sin internet.
struct Asset {
    std::string kind;   ///< "luz", "material" o "mueble".
    std::string id;     ///< Identificador de Poly Haven.
    std::string name;   ///< En español.
    std::string words;  ///< Para buscar, sin tildes.
    Vec3 size;          ///< En metros: ancho, alto y fondo de un mueble; lados de la foto de un material; 0 en las luces.
    int64_t bytes = 0;  ///< Lo que ocupa la descarga, más o menos.
};
const std::vector<Asset>& catalog();

/// Descarga una luz, un material o un mueble, esté o no en catalog(). Comprueba el
/// tamaño y el resumen MD5 que da Poly Haven. Solo se llama si la persona lo pide.
/// `progress` recibe de 0 a 1. Lanza std::runtime_error; si falla, no deja nada a medias.
void install(const std::string& kind, const std::string& id, const std::function<void(double)>& progress = {}, std::stop_token stop = {});
/// Archivo principal ya descargado: la imagen de la luz, la malla del mueble o el
/// color del material. Vacío si no está.
std::filesystem::path installed(const std::string& kind, const std::string& id);

}  // namespace ff::library
