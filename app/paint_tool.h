#pragma once

#include "editor.h"

#include "ff/paint.h"

#include <memory>
#include <optional>

namespace ff {

/// Pincel de la vista 3D: convierte lo que se arrastra en pintura del nodo
/// «Pintar» seleccionado.
class PaintTool {
public:
    explicit PaintTool(Editor& editor) : editor_(editor) {}

    /// Nodo seleccionado y malla que se está viendo.
    void setNode(NodeId node);
    void setGeometry(std::shared_ptr<const Geometry> geometry);

    /// Cierto si el nodo es de pintar y lo que se ve sale de él.
    bool ready() const;
    /// Atributo que se está pintando y que no se ve por sí solo, o vacío.
    std::string hiddenAttribute() const;

    /// Empieza a pintar donde apunta el rayo. Falso si ahí no hay malla.
    bool press(const Ray& ray, bool erase);
    void drag(const Ray& ray);
    void release();
    bool painting() const { return painting_; }

    /// Tamaño del pincel dividido por lo lejos que está la malla, o nada si no se apunta a ella.
    std::optional<float> apparentSize(const Ray& ray);
    /// Cambia el tamaño del pincel.
    void scale(double factor);

private:
    const Node* node() const;
    const SurfacePicker* picker();
    void add(const Ray& ray);
    void store();

    Editor& editor_;
    NodeId node_ = kNoNode;
    std::shared_ptr<const Geometry> geometry_, picked_;
    std::unique_ptr<SurfacePicker> picker_;

    bool painting_ = false;
    bool broken_ = false;  ///< El puntero ha salido de la malla: lo siguiente es otro recorrido.
    int serial_ = 0;
    Ray last_;
    std::optional<Vec3> lastPlace_;
    std::string before_;  ///< Lo pintado antes de este recorrido.
    std::vector<Stroke> strokes_;
};

}  // namespace ff
