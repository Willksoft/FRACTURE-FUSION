#include "paint_tool.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

namespace ff {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("ff::PaintTool", text); }

}  // namespace

void PaintTool::setNode(NodeId node) {
    if (node == node_) return;
    release();
    node_ = node;
}

void PaintTool::setGeometry(std::shared_ptr<const Geometry> geometry) { geometry_ = std::move(geometry); }

const Node* PaintTool::node() const {
    const Node* n = editor_.graph().find(node_);
    return n && n->type == "paint" ? n : nullptr;
}

bool PaintTool::ready() const {
    if (!node()) return false;
    const NodeId shown = editor_.graph().displayNode();
    if (shown == kNoNode) return false;
    const auto used = editor_.graph().upstream(shown);
    return std::find(used.begin(), used.end(), node_) != used.end();
}

std::string PaintTool::hiddenAttribute() const {
    if (!ready()) return {};
    const auto& params = node()->params;
    const auto& kind = std::get<std::string>(params.at("kind"));
    if (kind == "mask") return std::string(kMask);
    if (kind == "pin") return std::string(attr::pin);
    if (kind == "bone") return boneAttribute(std::get<int>(params.at("bone")));
    return {};
}

const SurfacePicker* PaintTool::picker() {
    // Mientras se pinta no cambia: con «Relieve», el pincel subiría por lo que él mismo levanta.
    if (painting_) return picker_.get();
    if (picked_ != geometry_) {
        picked_ = geometry_;
        picker_ = picked_ && picked_->primCount() > 0 ? std::make_unique<SurfacePicker>(*picked_) : nullptr;
    }
    return picker_.get();
}

bool PaintTool::press(const Ray& ray, bool erase) {
    if (!ready() || painting_ || !picker() || !picker_->pick(ray)) return false;
    const auto& params = node()->params;
    const auto real = [&](const char* name) { return float(std::get<double>(params.at(name))); };
    Stroke s;
    s.radius = real("radius");
    s.strength = real("strength");
    s.hardness = real("hardness");
    s.color = std::get<Vec3>(params.at("color"));
    s.erase = erase;
    const auto& mirror = std::get<std::string>(params.at("mirror"));
    s.mirror = mirror == "none" ? -1 : mirror[0] - 'x';
    before_ = std::get<std::string>(params.at("strokes"));
    if (!before_.empty() && before_.back() != '\n') before_ += '\n';
    strokes_ = {s};
    lastPlace_.reset();
    broken_ = false;
    painting_ = true;
    ++serial_;
    last_ = ray;
    add(ray);
    store();
    return true;
}

void PaintTool::add(const Ray& ray) {
    const auto hit = picker_->pick(ray);
    if (!hit) {
        broken_ = true;
        return;
    }
    const auto& dab = hit->dab;
    if (broken_ && !strokes_.back().dabs.empty()) {
        Stroke next = strokes_.back();
        next.dabs.clear();
        strokes_.push_back(std::move(next));
        lastPlace_.reset();
    }
    broken_ = false;
    if (lastPlace_ && (dab.place - *lastPlace_).norm() < strokes_.back().radius * 0.2f) return;
    lastPlace_ = dab.place;
    strokes_.back().dabs.push_back(dab);
}

void PaintTool::drag(const Ray& ray) {
    if (!painting_) return;
    // Un movimiento rápido salta mucho de una vez: se rellena el camino para seguir la superficie.
    int steps = 1;
    if (const auto hit = picker_->pick(ray); hit && lastPlace_)
        steps = std::clamp(int(std::ceil((hit->dab.place - *lastPlace_).norm() / (strokes_.back().radius * 0.5f))), 1, 64);
    const Ray from = last_;
    for (int i = 1; i <= steps; ++i) {
        const float t = float(i) / float(steps);
        Ray between = ray;
        between.origin = from.origin + (ray.origin - from.origin) * t;
        between.direction = (from.direction + (ray.direction - from.direction) * t).normalized();
        add(between);
    }
    last_ = ray;
    store();
}

void PaintTool::release() {
    if (!painting_) return;
    painting_ = false;
    strokes_.clear();
    editor_.endStep();
}

void PaintTool::store() {
    std::string text = before_;
    for (const Stroke& s : strokes_)
        if (!s.dabs.empty()) text += strokeText(s);
    editor_.edit(tr("Pintar"), [&](Graph& g) { g.setParam(node_, "strokes", text); },
                 std::to_string(node_) + ".paint" + std::to_string(serial_));
}

std::optional<float> PaintTool::apparentSize(const Ray& ray) {
    if (!ready() || !picker()) return {};
    const auto hit = picker_->pick(ray);
    if (!hit) return {};
    return float(std::get<double>(node()->params.at("radius"))) / std::max((hit->place - ray.origin).norm(), 1e-6f);
}

void PaintTool::scale(double factor) {
    if (!node()) return;
    const double radius = std::get<double>(node()->params.at("radius")) * factor;
    editor_.edit(tr("Cambiar el tamaño del pincel"), [&](Graph& g) { g.setParam(node_, "radius", radius); }, std::to_string(node_) + ".radius");
}

}  // namespace ff
