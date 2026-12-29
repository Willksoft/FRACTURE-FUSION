#pragma once

#include "ff/create.h"
#include "ff/library.h"

/// Ayudante con inteligencia artificial: escribe guiones, modela objetos y cambia
/// escenas. Puede ser un modelo abierto dentro del equipo, sin cuenta ni internet, o
/// un servicio con la clave de quien lo usa. Todo lo que hace son nodos normales.
namespace ff::assistant {

enum class Service {
    Local,       ///< El modelo que instala el programa.
    Compatible,  ///< Cualquiera que hable como OpenAI: Ollama, LM Studio, OpenRouter...
    Anthropic,
};

struct Settings {
    Service service = Service::Local;
    std::string url;    ///< Solo en Compatible: «http://localhost:11434/v1».
    std::string model;  ///< Vacío: el de siempre.
    std::string key;    ///< Nunca se guarda en el proyecto ni sale en la lista de procesos.
    /// Para las pruebas: responde en lugar de internet.
    std::function<library::Response(const library::Request&, std::stop_token)> transport = {};
};

/// Ayudante por defecto según las variables FF_IA_URL, FF_IA_MODELO y FF_IA_CLAVE,
/// o ANTHROPIC_API_KEY. Sin ellas, el del equipo.
Settings fromEnvironment();

/// El modelo del equipo. Son unos 3 GB, que se descargan una vez y con permiso.
bool installed();
int64_t installBytes();
void install(const std::function<void(double)>& progress = {}, std::stop_token stop = {});

struct Question {
    std::string rules, text;
    std::string schema;  ///< Si no está vacío, la respuesta es JSON con esta forma.
    std::filesystem::path picture;  ///< Imagen que se le enseña; opcional.
    int longest = 1500;  ///< Palabras, más o menos.
};
/// Lanza std::runtime_error con un mensaje para la persona.
std::string ask(const Settings& settings, const Question& question, std::stop_token stop = {});

/// Escribe un guion a partir de una idea. Con `current`, cambia ese guion.
std::string writeScript(const Settings& settings, const std::string& idea, const std::string& current = {}, std::stop_token stop = {});

/// Modela algo que no está entre lo conocido, con el nodo «Objeto por piezas». Comprueba
/// que se puede calcular y, si no, le explica el fallo y lo intenta otra vez.
create::Object model(const Settings& settings, const std::string& description, const std::filesystem::path& picture = {}, std::stop_token stop = {});

/// Cambia la escena según lo que se pide: «haz que sea de noche», «acerca la cámara a
/// Ana». Devuelve lo que ha hecho, un renglón por cambio. Si falla, no toca nada.
std::vector<std::string> edit(const Settings& settings, Graph& graph, const std::string& request, std::stop_token stop = {}, const std::filesystem::path& folder = {});
/// Los nodos que hay, uno por renglón, con sus entradas y sus datos. Con `search`, solo los que tengan que ver.
std::string nodeGuide(std::string_view search = {}, bool brief = false);

/// Lo mismo, pero con los cambios ya escritos en JSON.
std::vector<std::string> apply(Graph& graph, std::string_view changes, const std::filesystem::path& folder = {});
/// La escena en pocas líneas: cada nodo con lo que se ha cambiado en él.
std::string describe(const Graph& graph);

/// Reglas del lenguaje de piezas y del guion, para quien quiera escribirlos.
std::string_view scriptRules();
std::string_view pieceRules();

}  // namespace ff::assistant
