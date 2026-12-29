#include "screenplay/places.h"

#include "ff/create.h"
#include "words.h"

namespace ff::screenplay {
namespace {

using words::hasAny;

enum class Hour { Day, Sunset, Night };

Hour hourOf(const std::string& text) {
    const std::string t = words::plain(text);
    if (hasAny(t, {"noche", "madrugada", "medianoche"})) return Hour::Night;
    if (hasAny(t, {"atardecer", "amanecer", "anochecer", "ocaso", "alba"})) return Hour::Sunset;
    return Hour::Day;
}

ParamMap lightFor(Hour hour, bool inside) {
    ParamMap p{{"use_camera", true}, {"ground", false}};
    const auto set = [&](double sun, double height, double turn, double size, const Vec3& color, double sky, const Vec3& skyColor, double exposure) {
        p["sun"] = sun, p["sun_height"] = height, p["sun_turn"] = turn, p["sun_size"] = size, p["sun_color"] = color, p["sky"] = sky, p["sky_color"] = skyColor, p["exposure"] = exposure;
    };
    // Dentro, el sol entra por las ventanas de la izquierda.
    if (inside) {
        if (hour == Hour::Day) set(6, 30, -100, 2, Vec3(1, 0.95f, 0.87f), 2.4, Vec3(0.72f, 0.82f, 0.95f), 0.9);
        if (hour == Hour::Sunset) set(6, 14, -98, 3, Vec3(1, 0.62f, 0.32f), 1.3, Vec3(0.75f, 0.68f, 0.72f), 1.2);
        if (hour == Hour::Night) set(0.35, 38, -100, 3, Vec3(0.55f, 0.7f, 1), 0.12, Vec3(0.28f, 0.42f, 0.75f), 1.6);
    } else {
        if (hour == Hour::Day) set(4.5, 42, -48, 2, Vec3(1, 0.95f, 0.87f), 1.1, Vec3(0.55f, 0.72f, 0.95f), 0);
        if (hour == Hour::Sunset) set(4, 10, -62, 3, Vec3(1, 0.6f, 0.3f), 0.8, Vec3(0.78f, 0.62f, 0.62f), 0.5);
        if (hour == Hour::Night) set(0.3, 45, -40, 4, Vec3(0.55f, 0.7f, 1), 0.07, Vec3(0.2f, 0.32f, 0.6f), 1.8);
    }
    return p;
}

Place::Thing piece(const char* name, const char* kind, float x, float z, double turn = 0, ParamMap more = {}) {
    more["kind"] = std::string(kind), more["position"] = Vec3(x, 0, z), more["turn"] = turn;
    return {"furniture", name, std::move(more)};
}

ParamMap walls(double width, double depth, int windows, int back, const Vec3& wall, const char* floor = "planks", const Vec3& floorColor = Vec3(0.62f, 0.44f, 0.29f)) {
    return {{"width", width}, {"depth", depth}, {"windows", windows}, {"back_windows", back}, {"wall_color", wall}, {"floor", std::string(floor)}, {"floor_color", floorColor}};
}

}  // namespace

Place placeFor(const std::string& name, const std::string& time, bool inside) {
    const std::string t = words::plain(name);
    const Hour hour = hourOf(time);
    Place p;
    p.label = name;
    p.light = lightFor(hour, inside);
    // De noche se encienden las lámparas; de día apenas se notan.
    const double lamp = hour == Hour::Night ? 5.0 : hour == Hour::Sunset ? 3.0 : 0.8;
    p.stands = {{{0.75f, 0, 0.7f}, -75}, {{-0.7f, 0, 0.75f}, 75}, {{0.05f, 0, 1.35f}, 180}, {{-1.6f, 0, 0.9f}, 80}, {{1.7f, 0, 0.6f}, -80}};
    if (!inside) {
        std::string kind = "street";
        if (hasAny(t, {"parque", "jardin", "bosque", "campo", "prado", "monte", "montana", "selva", "rio", "lago"})) kind = "park";
        else if (hasAny(t, {"playa", "costa", "mar", "orilla"})) kind = "beach";
        else if (hasAny(t, {"desierto", "dunas", "sahara", "planeta", "marte"})) kind = "desert";
        else p.guessed = !hasAny(t, {"calle", "plaza", "avenida", "ciudad", "barrio", "pueblo", "acera", "fachada"});
        p.things.push_back({"outdoors", name, {{"kind", kind}, {"night", hour == Hour::Night}}});
        p.stands = {{{0.75f, 0, 0}, -80}, {{-0.7f, 0, 0}, 80}, {{0.05f, 0, 0.75f}, 180}, {{-1.8f, 0, 0.3f}, 80}, {{1.9f, 0, 0.2f}, -80}};
        p.door = {5.5f, 0, 0.2f};
        p.walkMin = {-8, 0, -0.8f}, p.walkMax = {8, 0, 2.5f};
        p.wideCamera = {2.2f, 1.55f, 7.2f}, p.wideTarget = {0, 1.25f, -0.5f}, p.wideFov = 38;
        p.cameraMin = {-9, 0.25f, -0.4f}, p.cameraMax = {9, 4, 11};
        if (kind == "park" || kind == "street") {
            p.things.push_back({"object", "Banco", create::object("banco").value_or(create::Object{}).params});
            p.things.back().params["position"] = Vec3(-2.6f, 0, -1.2f);
            p.seats = {{{-2.95f, 0, -0.72f}, 0}, {{-2.25f, 0, -0.72f}, 0}};
        }
        p.surfaces = {{0.1f, 0, 0.1f}, {-0.5f, 0, -0.6f}, {1.2f, 0, -0.7f}};
        p.ambience = kind == "street" ? "calle" : kind == "park" ? (hour == Hour::Night ? "grillos" : "pajaros") : kind == "beach" ? "olas" : "viento";
        p.ground = kind == "street" ? "piedra" : kind == "park" ? "grava" : "arena";
        return p;
    }
    p.ambience = "habitacion";
    if (hasAny(t, {"cocina"})) {
        p.ground = "piedra";
        p.things = {{"room", name, walls(5.4, 4.6, 1, 1, {0.8f, 0.8f, 0.75f}, "tiles", {0.72f, 0.69f, 0.63f})}, piece("Encimera", "counter", 1.2f, -1.95f, 0, {{"color", Vec3(0.2f, 0.29f, 0.27f)}}),
                    piece("Mesa", "table", -0.5f, -0.35f), piece("Silla 1", "chair", 0.62f, -0.4f, -90), piece("Silla 2", "chair", -1.62f, -0.35f, 90), piece("Planta", "plant", -2.35f, -1.95f, 0, {{"size", 0.8}}),
                    piece("Lámpara", "lamp", -1.35f, -1.95f, 0, {{"light", lamp}})};
        p.seats = {{{0.22f, 0, -0.4f}, -90}, {{-1.22f, 0, -0.35f}, 90}};
        p.surfaces = {{-0.2f, 0.75f, -0.2f}, {-0.75f, 0.75f, -0.45f}, {1.0f, 0.92f, -1.9f}, {1.8f, 0.92f, -1.95f}};
        p.door = {2.3f, 0, 1.12f};
        p.walkMin = {-2.2f, 0, 0.4f}, p.walkMax = {2.3f, 0, 2};
        p.cameraMin.x() = -2.45f, p.cameraMax.x() = 2.45f;
        return p;
    }
    if (hasAny(t, {"dormitorio", "habitacion", "alcoba", "cuarto", "hospital", "hotel"})) {
        const bool clinic = hasAny(t, {"hospital"});
        p.things = {{"room", name, clinic ? walls(5.6, 4.8, 2, 0, {0.78f, 0.83f, 0.83f}, "tiles", {0.75f, 0.77f, 0.77f}) : walls(5.6, 4.8, 2, 0, {0.6f, 0.65f, 0.68f})},
                    piece("Cama", "bed", -0.6f, -1.25f, 0, {{"color", clinic ? Vec3(0.7f, 0.77f, 0.8f) : Vec3(0.35f, 0.42f, 0.5f)}}), piece("Lámpara", "lamp", 0.75f, -2.0f, 0, {{"light", lamp}}),
                    piece("Sillón", "armchair", 1.9f, -1.3f, -35, {{"color", Vec3(0.55f, 0.5f, 0.42f)}}), piece("Cuadro", "picture", -0.6f, -2.38f, 0, {{"color", Vec3(0.55f, 0.42f, 0.3f)}})};
        p.seats = {{{1.63f, 0, -0.82f}, -35}, {{0.5f, 0, -0.6f}, 60}};
        p.surfaces = {{-0.9f, 0.6f, -0.2f}, {0.9f, 0, -0.9f}};
        p.door = {2.4f, 0, 1.2f};
        p.cameraMin.x() = -2.5f, p.cameraMax.x() = 2.5f;
        return p;
    }
    if (hasAny(t, {"oficina", "despacho", "comisaria", "consulta", "clase", "aula", "estudio", "laboratorio", "biblioteca", "libreria"})) {
        p.things = {{"room", name, walls(6, 5, 2, 0, {0.66f, 0.66f, 0.61f})}, piece("Escritorio", "desk", 0, -0.85f, 180), piece("Silla del escritorio", "chair", 0, -1.68f, 0), piece("Silla de visita", "chair", 0.7f, 0.05f, 205),
                    piece("Estantería 1", "shelf", -1.1f, -2.3f, 0, {{"seed", 1}}), piece("Estantería 2", "shelf", 0, -2.3f, 0, {{"seed", 2}}), piece("Estantería 3", "shelf", 1.1f, -2.3f, 0, {{"seed", 3}}),
                    piece("Lámpara", "lamp", 2.3f, -2.0f, 0, {{"light", lamp}}), piece("Planta", "plant", -2.5f, -1.9f)};
        if (const auto laptop = create::object("portátil")) {
            p.things.push_back({laptop->type, "Portátil", laptop->params});
            p.things.back().params["position"] = Vec3(-0.35f, 0.74f, -0.85f);
            p.things.back().params["turn"] = 180.0;
        }
        p.seats = {{{0, 0, -1.25f}, 0}, {{0.55f, 0, -0.3f}, 205}};
        p.surfaces = {{0.4f, 0.74f, -0.75f}, {0.1f, 0.74f, -0.7f}, {-0.6f, 0.74f, -0.7f}};
        return p;
    }
    if (hasAny(t, {"bar", "cafeteria", "cafe", "restaurante", "taberna", "cantina", "pub"})) {
        p.things = {{"room", name, walls(7.5, 5.5, 2, 0, {0.36f, 0.24f, 0.19f}, "planks", {0.42f, 0.28f, 0.18f})}, piece("Barra", "counter", 1.6f, -2.0f, 0, {{"color", Vec3(0.2f, 0.12f, 0.08f)}}),
                    piece("Taburete 1", "stool", 0.9f, -1.35f), piece("Taburete 2", "stool", 1.7f, -1.35f), piece("Taburete 3", "stool", 2.5f, -1.35f), piece("Mesa", "table", -0.8f, -0.35f),
                    piece("Silla 1", "chair", 0.32f, -0.4f, -90), piece("Silla 2", "chair", -1.92f, -0.35f, 90), piece("Mesa del fondo", "table", -2.4f, -1.95f), piece("Lámpara 1", "lamp", -0.9f, -2.35f, 0, {{"light", lamp * 1.3}}),
                    piece("Lámpara 2", "lamp", 3.35f, -2.2f, 0, {{"light", lamp * 1.3}}), piece("Cuadro", "picture", -2.2f, -2.73f, 0, {{"color", Vec3(0.5f, 0.2f, 0.1f)}})};
        for (const auto& [what, at] : {std::pair{"botella de vidrio verde", Vec3(1.1f, 0.92f, -2.1f)}, {"botella de vidrio marrón", Vec3(1.25f, 0.92f, -2.15f)}, {"vaso", Vec3(1.8f, 0.92f, -1.95f)}, {"taza blanca", Vec3(-0.55f, 0.75f, -0.3f)}, {"vela", Vec3(-0.85f, 0.75f, -0.4f)}})
            if (const auto made = create::object(what)) {
                p.things.push_back({made->type, made->name, made->params});
                p.things.back().params["position"] = at;
            }
        p.seats = {{{-0.08f, 0, -0.4f}, -90}, {{-1.52f, 0, -0.35f}, 90}};
        p.surfaces = {{-1.1f, 0.75f, -0.25f}, {-0.6f, 0.75f, -0.55f}, {2.2f, 0.92f, -1.9f}};
        p.door = {3.35f, 0, 1.55f};
        p.walkMin = {-3, 0, 0.45f}, p.walkMax = {3.3f, 0, 2.4f};
        p.cameraMin.x() = -3.5f, p.cameraMax.x() = 3.5f;
        p.wideCamera = {2.2f, 1.6f, 4.6f}, p.wideTarget = {-0.2f, 0.95f, -0.8f};
        p.ambience = "gente";
        return p;
    }
    if (hasAny(t, {"pasillo", "almacen", "nave", "garaje", "sotano", "taller", "celda", "carcel", "prision", "cueva", "tunel"})) {
        const bool small = hasAny(t, {"pasillo", "celda", "carcel", "prision"});
        p.ground = "piedra";
        p.things = {{"room", name, walls(small ? 5 : 8, 5, small ? 0 : 1, small ? 1 : 2, {0.45f, 0.45f, 0.43f}, "concrete", {0.42f, 0.41f, 0.39f})}, piece("Silla", "chair", -1.1f, -1.0f, 25), piece("Lámpara", "lamp", 1.9f, -2.0f, 0, {{"light", lamp + 2}})};
        for (const auto& [what, at] : {std::pair{"caja grande", Vec3(-1.9f, 0, -2.0f)}, {"caja", Vec3(-1.35f, 0, -2.05f)}, {"cofre", Vec3(0.6f, 0, -2.0f)}})
            if (const auto made = create::object(what)) {
                p.things.push_back({made->type, made->name, made->params});
                p.things.back().params["position"] = at;
            }
        p.seats = {{{-0.92f, 0, -0.6f}, 25}};
        p.surfaces = {{0.6f, 0.45f, -2.0f}, {0.2f, 0, -0.5f}};
        p.door = {small ? 2.1f : 3.5f, 0, 1.3f};
        return p;
    }
    p.guessed = !hasAny(t, {"salon", "sala", "casa", "piso", "apartamento", "comedor", "recibidor", "entrada"});
    p.things = {{"room", name, walls(6, 5, 2, 0, {0.78f, 0.75f, 0.69f})}, piece("Sofá", "sofa", 0, -1.7f), piece("Sillón", "armchair", -1.95f, -0.2f, 70, {{"color", Vec3(0.5f, 0.28f, 0.16f)}, {"leather", true}}),
                piece("Mesa baja", "coffee_table", -0.25f, -0.4f), piece("Alfombra", "rug", 0, -0.45f, 0, {{"color", Vec3(0.45f, 0.2f, 0.16f)}}), piece("Estantería", "shelf", 2.2f, -2.3f), piece("Lámpara", "lamp", 1.4f, -2.0f, 0, {{"light", lamp}}),
                piece("Planta", "plant", -2.5f, -2.0f), piece("Cuadro", "picture", 0, -2.48f, 0, {{"color", Vec3(0.2f, 0.35f, 0.45f)}})};
    p.seats = {{{0.62f, 0, -1.18f}, 0}, {{-0.62f, 0, -1.18f}, 0}, {{-1.5f, 0, -0.04f}, 70}};
    p.surfaces = {{-0.1f, 0.4f, -0.35f}, {-0.5f, 0.4f, -0.45f}, {-0.35f, 0.4f, -0.25f}};
    return p;
}

}  // namespace ff::screenplay
