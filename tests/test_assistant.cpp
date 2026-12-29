#include "ff/assistant.h"
#include "ff/files.h"
#include "ff/screenplay.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <deque>

using namespace ff;
using Json = nlohmann::json;
using Catch::Matchers::ContainsSubstring;

namespace {

/// Servicio de mentira: contesta lo que se le diga y guarda lo que se le pide.
struct Fake {
    std::deque<library::Response> answers;
    std::vector<library::Request> asked;

    assistant::Settings settings(assistant::Service service) {
        assistant::Settings s;
        s.service = service, s.url = "https://ia.example/v1/", s.model = "modelo", s.key = "secreto";
        s.transport = [this](const library::Request& r, std::stop_token) {
            asked.push_back(r);
            if (answers.empty()) throw std::runtime_error("sin respuestas");
            auto a = answers.front();
            answers.pop_front();
            return a;
        };
        return s;
    }
    void say(const std::string& text) {
        library::Response r;
        r.status = 200, r.body = Json{{"choices", Json::array({Json{{"finish_reason", "stop"}, {"message", {{"content", text}}}}})}}.dump();
        answers.push_back(r);
    }
    void raw(int status, const std::string& body) {
        library::Response r;
        r.status = status, r.body = body;
        answers.push_back(r);
    }
};

Graph room() {
    Graph g;
    create::add(g, "una taza roja");
    return g;
}

}  // namespace

TEST_CASE("la consulta a un servicio compatible lleva lo que toca", "[assistant]") {
    Fake fake;
    fake.say("<think>a ver</think>hola");
    const auto s = fake.settings(assistant::Service::Compatible);
    assistant::Question q;
    q.rules = "reglas", q.text = "¿qué tal?", q.schema = R"({"type":"object"})";
    CHECK(assistant::ask(s, q) == "hola");
    REQUIRE(fake.asked.size() == 1);
    CHECK(fake.asked[0].url == "https://ia.example/v1/chat/completions");
    CHECK(std::count(fake.asked[0].headers.begin(), fake.asked[0].headers.end(), "Authorization: Bearer secreto") == 1);
    const Json body = Json::parse(fake.asked[0].body);
    CHECK(body["model"] == "modelo");
    CHECK(body["messages"][1]["content"] == "¿qué tal?");
    CHECK(body["response_format"]["json_schema"]["schema"]["type"] == "object");
}

TEST_CASE("la consulta a Anthropic y sus formas de terminar", "[assistant]") {
    Fake fake;
    auto s = fake.settings(assistant::Service::Anthropic);
    assistant::Question q;
    q.text = "hola", q.schema = R"({"type":"object"})";
    fake.raw(200, R"({"stop_reason":"schema_enforcement_failed","content":[{"type":"text","text":"mal"}]})");
    fake.raw(200, R"({"stop_reason":"end_turn","content":[{"type":"thinking","thinking":""},{"type":"text","text":"bien"}]})");
    CHECK(assistant::ask(s, q) == "bien");
    REQUIRE(fake.asked.size() == 2);
    CHECK(fake.asked[0].url == "https://api.anthropic.com/v1/messages");
    const Json body = Json::parse(fake.asked[0].body);
    CHECK_FALSE(body.contains("temperature"));
    CHECK(body["output_config"]["format"]["type"] == "json_schema");

    fake.raw(200, R"({"stop_reason":"refusal","content":[]})");
    CHECK_THROWS_WITH(assistant::ask(s, q), ContainsSubstring("no quiere"));
    fake.raw(401, R"({"error":{"message":"invalid x-api-key"}})");
    CHECK_THROWS_WITH(assistant::ask(s, q), ContainsSubstring("no acepta la clave"));
    fake.raw(200, "no es json");
    CHECK_THROWS(assistant::ask(s, q));
    s.key.clear();
    CHECK_THROWS_WITH(assistant::ask(s, q), ContainsSubstring("Falta la clave"));
}

TEST_CASE("los cambios escritos por la IA se aplican a la escena", "[assistant]") {
    Graph g = room();
    const auto done = assistant::apply(g, R"(Claro: {"cambios":[
        {"accion":"poner","nodo":"taza","dato":"position","valor":[1,"0,5",2]},
        {"accion":"clave","nodo":"taza","dato":"turn","fotograma":1,"valor":0},
        {"accion":"clave","nodo":"taza","dato":"turn","fotograma":24,"valor":90},
        {"accion":"objeto","nombre":"Trofeo","piezas":"cilindro 0 0 0 0.05 0.02 madera\ncono 0 0.02 0 0.04 0.2 oro","sitio":[0,0,1]}]})");
    CHECK(done.size() == 4);
    const Node* cup = nullptr;
    for (const auto& [id, n] : g.nodes())
        if (n.type == "object" && n.name != "Trofeo") cup = &n;
    REQUIRE(cup);
    CHECK(std::get<Vec3>(cup->params.at("position")) == Vec3(1, 0.5f, 2));
    CHECK(cup->keys.at("turn").size() == 2);
    REQUIRE(g.findByName("Trofeo"));
    CHECK(std::get<Vec3>(g.findByName("Trofeo")->params.at("position")) == Vec3(0, 0, 1));
    CHECK_THAT(assistant::describe(g), ContainsSubstring("Trofeo"));
}

TEST_CASE("un cambio que no vale deja la escena como estaba", "[assistant]") {
    Graph g = room();
    const std::string before = assistant::describe(g);
    for (const char* bad : {R"([{"accion":"quitar","nodo":"taza"},{"accion":"poner","nodo":"nadie","dato":"x","valor":1}])", R"([{"accion":"poner","nodo":"taza","dato":"no_existe","valor":1}])",
                            R"([{"accion":"poner","nodo":"taza","dato":"position","valor":[1,2]}])", R"([{"accion":"clave","nodo":"taza","dato":"turn","fotograma":-4,"valor":1}])",
                            R"([{"accion":"explotar"}])", R"([3])", R"([{"accion":7}])", "nada", "", "{", "[[[[", R"([{"accion":"objeto","nombre":"x","piezas":"caja 0 0"}])"}) {
        INFO(bad);
        CHECK_THROWS_AS(assistant::apply(g, bad), std::exception);
        CHECK(assistant::describe(g) == before);
    }
}

TEST_CASE("la IA no puede escribir código que se ejecute", "[assistant]") {
    Graph g;
    const NodeId id = g.addNode("python");
    const std::string name = g.find(id)->name, before = assistant::describe(g);
    for (const ParamSpec& p : g.typeOf(*g.find(id)).params) {
        const std::string change = Json::array({Json{{"accion", "poner"}, {"nodo", name}, {"dato", p.name}, {"valor", "import os"}}}).dump();
        CHECK_THROWS_WITH(assistant::apply(g, change), ContainsSubstring("código"));
    }
    CHECK(assistant::describe(g) == before);
}

TEST_CASE("si la IA se equivoca, se le explica y se le deja repetir", "[assistant]") {
    Fake fake;
    const auto s = fake.settings(assistant::Service::Compatible);
    Graph g = room();
    fake.say(R"({"cambios":[{"accion":"poner","nodo":"taza","dato":"altura","valor":1}]})");
    fake.say(R"({"cambios":[{"accion":"poner","nodo":"taza","dato":"position","valor":[0,1,0]}]})");
    CHECK(assistant::edit(s, g, "sube la taza un metro").size() == 1);
    REQUIRE(fake.asked.size() == 2);
    CHECK_THAT(fake.asked[1].body, ContainsSubstring("no tiene el dato"));

    fake.say("caja 0 0\n");
    fake.say("Aquí tienes:\n```\ncaja 0 0 0 0.1 0.1 0.1 madera\nesfera 0 0.15 0 0.05 metal\n```\nEspero que te guste");
    const auto made = assistant::model(s, "un pisapapeles");
    CHECK(std::get<std::string>(made.params.at("parts")) == "caja 0 0 0 0.1 0.1 0.1 madera\nesfera 0 0.15 0 0.05 metal\n");
}

TEST_CASE("un guion escrito por la IA llega limpio", "[assistant]") {
    Fake fake;
    fake.say("```\n**TÍTULO: Prueba**\n\nINT. SALÓN - NOCHE\n\nAna entra.\n\nANA\nHola.\n```");
    const std::string text = assistant::writeScript(fake.settings(assistant::Service::Compatible), "algo");
    CHECK(text.find('*') == std::string::npos);
    CHECK(text.find('`') == std::string::npos);
    CHECK(screenplay::read(text).scenes.size() == 1);
}
