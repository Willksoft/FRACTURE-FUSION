#include "ff/render/render_nodes.h"

#include "ff/node_type.h"
#include "ff/render/path_tracer.h"

namespace ff {
namespace {

Geometry render(CookContext& c) {
    const Geometry& scene = c.input(0);
    if (scene.picture && scene.primCount() == 0) throw CookError("Esto ya es una imagen: conecta aquí una escena en 3D");
    const int width = c.getInt("width"), height = c.getInt("height"), samples = c.getInt("samples");
    OrbitCamera camera;
    if (const Bounds b = scene.bounds(); b.valid()) camera.frame(b, float(width) / float(height));
    PathTracer tracer(std::make_shared<const Geometry>(scene), camera, width, height, c.getBool("transparent"),
                      c.getBool("gpu") ? RenderDevice::Auto : RenderDevice::Cpu);
    while (tracer.samples() < samples)
        if (!tracer.addSample(c.stopToken())) throw Cancelled{};
    Geometry out;
    out.picture = std::make_shared<const Picture>(tracer.picture(c.getBool("denoise"), c.stopToken()));
    c.checkCancelled();
    return out;
}

}  // namespace

void registerRenderNodes() {
    static const bool once = [] {
        Registry::extend({.id = "image_render", .label = "Renderizar escena", .category = "Composición",
                          .description = "Convierte una escena en 3D en una imagen que se puede retocar y componer. Usa la cámara del nodo «Escena».",
                          .inputs = {{"Escena"}},
                          .params = {ParamSpec::integer("width", "Ancho", 640, 64, 1920).limits(1, 8192),
                                     ParamSpec::integer("height", "Alto", 360, 64, 1080).limits(1, 8192),
                                     ParamSpec::integer("samples", "Muestras", 16, 1, 256).limits(1, 100000).tip("Más muestras, menos grano y más tiempo."),
                                     ParamSpec::boolean("denoise", "Limpiar con IA", true).tip("Quita el grano. Se calcula en este equipo, sin internet."),
                                     ParamSpec::boolean("transparent", "Fondo transparente", false)
                                         .tip("Quita el cielo para poner otro fondo. El suelo de la escena sí se ve: quítalo en «Escena» si no lo quieres."),
                                     ParamSpec::boolean("gpu", "Usar la tarjeta gráfica", true).tip("Si no hay ninguna, se usa el procesador. La imagen es la misma.")},
                          .cook = render});
        return true;
    }();
    (void)once;
}

}  // namespace ff
