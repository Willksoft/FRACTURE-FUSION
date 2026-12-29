#include "formats/usd_scene.h"

#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>
#include <utility>

namespace ff::formats::usd {
namespace {

using Mat = Eigen::Matrix4d;
constexpr double kDegree = kPi / 180;
constexpr int kSides = 32;

Mat moved(const Vec3d& v) {
    Mat m = Mat::Identity();
    m.topRightCorner<3, 1>() = v;
    return m;
}
Mat scaled(const Vec3d& v) {
    Mat m = Mat::Identity();
    m.diagonal().head<3>() = v;
    return m;
}
Mat turned(const Eigen::Matrix3d& r) {
    Mat m = Mat::Identity();
    m.topLeftCorner<3, 3>() = r;
    return m;
}
Mat turned(const Value& v, size_t i) {
    const Eigen::Quaterniond q(v.number(4 * i), v.number(4 * i + 1), v.number(4 * i + 2), v.number(4 * i + 3));
    const double n = q.norm();
    return n > 1e-9 && std::isfinite(n) ? turned(q.normalized().toRotationMatrix()) : Mat(Mat::Identity());
}
Vec3d vectorOf(const Value& v, size_t i = 0) { return Vec3d(v.number(3 * i), v.number(3 * i + 1), v.number(3 * i + 2)); }

Mat stepAt(const Scene::Node::Step& s, double time) {
    using Kind = Scene::Node::Step::Kind;
    const ValuePtr v = s.value.at(time);
    if (!v || v->size() == 0) return Mat::Identity();
    Mat m = Mat::Identity();
    switch (s.kind) {
        case Kind::Move:
        case Kind::Scale: {
            Vec3d d = s.kind == Kind::Move ? Vec3d(Vec3d::Zero()) : Vec3d(Vec3d::Ones());
            if (s.axes.empty()) d = vectorOf(*v);
            else d[s.axes[0] - 'X'] = v->number(0);
            m = s.kind == Kind::Move ? moved(d) : scaled(d);
            break;
        }
        case Kind::Turn:
            // «XYZ»: primero gira alrededor de X.
            for (const char c : s.axes) {
                const double angle = v->number(s.axes.size() == 1 ? 0 : size_t(c - 'X')) * kDegree;
                m = turned(Eigen::AngleAxisd(angle, Vec3d::Unit(c - 'X')).toRotationMatrix()) * m;
            }
            break;
        case Kind::Orient: m = turned(*v, 0); break;
        case Kind::Matrix: m = matrixOf(*v); break;
    }
    if (!m.allFinite()) return Mat::Identity();
    if (!s.inverse) return m;
    const Mat back = m.inverse();
    return back.allFinite() ? back : Mat(Mat::Identity());
}

}  // namespace

Mat matrixOf(const Value& v, size_t index) {
    Mat m = Mat::Identity();
    if (v.width == 16 && v.count() > index)
        for (size_t k = 0; k < 16; ++k) m(Eigen::Index(k % 4), Eigen::Index(k / 4)) = v.number(16 * index + k);
    return m;
}

std::array<double, 4> sizesAt(const Scene::Body& b, double time) {
    std::array<double, 4> out = b.usual;
    for (size_t k = 0; k < out.size(); ++k)
        if (const auto v = b.sizes[k].at(time)) out[k] = v->number(0);
    return out;
}

std::vector<Vec3> solid(Scene::Body::Kind kind, const std::array<double, 4>& sizes, int axis, std::vector<int32_t>* starts, std::vector<int32_t>* vertices) {
    using Kind = Scene::Body::Kind;
    std::vector<Vec3> out;
    const auto face = [&](std::initializer_list<int> corners) {
        if (!vertices) return;
        vertices->insert(vertices->end(), corners.begin(), corners.end());
        starts->push_back(int32_t(vertices->size()));
    };
    if (kind == Kind::Cube) {
        const double h = sizes[0] / 2;
        for (int i = 0; i < 8; ++i) out.emplace_back(float(i & 1 ? h : -h), float(i & 2 ? h : -h), float(i & 4 ? h : -h));
        face({0, 2, 3, 1});
        face({4, 5, 7, 6});
        face({0, 1, 5, 4});
        face({2, 6, 7, 3});
        face({0, 4, 6, 2});
        face({1, 3, 7, 5});
        return out;
    }
    // `h` va a lo largo del eje; `a` y `b`, los otros dos en orden.
    const auto put = [&](double a, double b, double h) {
        out.push_back(axis == 0 ? Vec3(float(h), float(a), float(b)) : axis == 1 ? Vec3(float(b), float(h), float(a)) : Vec3(float(a), float(b), float(h)));
    };
    if (kind == Kind::Plane) {
        // El ancho va en X, o en Z si el plano mira a X; el largo, en Y, o en Z si mira a Y.
        const double w = sizes[0] / 2, l = sizes[1] / 2, a = axis == 2 ? w : l, b = axis == 2 ? l : w;
        put(a, b, 0);
        put(-a, b, 0);
        put(-a, -b, 0);
        put(a, -b, 0);
        face({0, 1, 2, 3});
        return out;
    }
    // Lo demás da vueltas alrededor del eje: radio y altura de cada anillo, de abajo arriba.
    std::vector<Vec2d> rings;
    const double r = sizes[0], half = sizes[1] / 2;
    const bool bottomPole = kind == Kind::Sphere || kind == Kind::Capsule, topPole = bottomPole || kind == Kind::Cone;
    if (kind == Kind::Sphere) {
        for (int i = 0; i <= kSides / 2; ++i) rings.emplace_back(r * std::sin(kPi * i / (kSides / 2)), -r * std::cos(kPi * i / (kSides / 2)));
    } else if (kind == Kind::Capsule) {
        constexpr int kQuarter = kSides / 4;
        // Con dos radios distintos, las puntas siguen sin arista la inclinación de los lados.
        const double lean = sizes[1] > 0 ? std::atan2(sizes[2] - sizes[3], sizes[1]) : 0, low = sizes[2] / std::cos(lean), high = sizes[3] / std::cos(lean);
        for (int i = 0; i <= kQuarter; ++i) {
            const double a = (kPi / 2 + lean) * i / kQuarter;
            rings.emplace_back(low * std::sin(a), -half - low * (std::sin(lean) + std::cos(a)));
        }
        for (int i = kQuarter; i >= 0; --i) {
            const double a = (kPi / 2 - lean) * i / kQuarter;
            rings.emplace_back(high * std::sin(a), half - high * (std::sin(lean) - std::cos(a)));
        }
    } else rings = {Vec2d(r, -half), Vec2d(kind == Kind::Cone ? 0 : r, half)};
    std::vector<int> first;
    for (size_t k = 0; k < rings.size(); ++k) {
        first.push_back(int(out.size()));
        const bool pole = (k == 0 && bottomPole) || (k + 1 == rings.size() && topPole);
        if (pole) put(0, 0, rings[k].y());
        else
            for (int i = 0; i < kSides; ++i) put(rings[k].x() * std::cos(2 * kPi * i / kSides), rings[k].x() * std::sin(2 * kPi * i / kSides), rings[k].y());
    }
    if (!vertices) return out;
    for (size_t k = 0; k + 1 < rings.size(); ++k)
        for (int i = 0; i < kSides; ++i) {
            const int j = (i + 1) % kSides, a = first[k], b = first[k + 1];
            if (k == 0 && bottomPole) face({a, b + j, b + i});
            else if (k + 2 == rings.size() && topPole) face({a + i, a + j, b});
            else face({a + i, a + j, b + j, b + i});
        }
    if (!bottomPole) {
        for (int i = kSides; i-- > 0;) vertices->push_back(first[0] + i);
        starts->push_back(int32_t(vertices->size()));
    }
    if (!topPole) {
        for (int i = 0; i < kSides; ++i) vertices->push_back(first.back() + i);
        starts->push_back(int32_t(vertices->size()));
    }
    return out;
}

Scene::Placed Scene::place(double time) const {
    struct Lists {
        ValuePtr positions, turns, scales, ids;
        std::set<double> hidden;
    };
    std::vector<Lists> lists(crowds.size());
    for (size_t i = 0; i < crowds.size(); ++i) {
        const Crowd& c = crowds[i];
        lists[i] = {c.positions.at(time), c.turns.at(time), c.scales.at(time), c.ids.at(time), {}};
        if (const auto v = c.hidden.at(time))
            for (size_t k = 0; k < v->size(); ++k) lists[i].hidden.insert(v->number(k));
    }
    Placed out;
    out.matrix.resize(nodes.size());
    out.visible.resize(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        const Node& n = nodes[i];
        Mat m = Mat::Identity();
        bool visible = true;
        for (const Node::Step& s : n.steps) m = m * stepAt(s, time);
        if (n.crowd >= 0) {
            const Lists& l = lists[size_t(n.crowd)];
            if (!l.positions || l.positions->count() <= n.item) visible = false;
            else {
                if (l.scales && l.scales->count() > n.item) m = scaled(vectorOf(*l.scales, n.item));
                if (l.turns && l.turns->count() > n.item) m = turned(*l.turns, n.item) * m;
                m = moved(vectorOf(*l.positions, n.item)) * m;
                if (!m.allFinite()) m = Mat::Identity();
                visible = !l.hidden.contains(l.ids && l.ids->count() > n.item ? l.ids->number(n.item) : double(n.item));
            }
        }
        if (const auto v = n.visibility.at(time)) visible = visible && v->text() != "invisible";
        const bool hangs = n.parent >= 0;
        out.matrix[i] = (hangs && !n.fresh ? out.matrix[size_t(n.parent)] : world) * m;
        out.visible[i] = visible && (!hangs || out.visible[size_t(n.parent)]);
    }
    return out;
}

std::vector<Mat> Scene::bones(const Skeleton& s, double time) const {
    const auto moves = s.moves.at(time), turns = s.turns.at(time), scales = s.scales.at(time);
    std::vector<Mat> out(s.parents.size());
    for (size_t i = 0; i < out.size(); ++i) {
        Mat m = s.rest[i];
        if (s.animated[i] >= 0 && moves && turns && scales) {
            const auto a = size_t(s.animated[i]);
            if (a < moves->count() && a < turns->count() && a < scales->count()) m = moved(vectorOf(*moves, a)) * turned(*turns, a) * scaled(vectorOf(*scales, a));
        }
        out[i] = s.parents[i] < 0 ? m : Mat(out[size_t(s.parents[i])] * m);
    }
    for (size_t i = 0; i < out.size(); ++i) out[i] = out[i] * s.inverseBind[i];
    return out;
}

std::vector<Vec3> Scene::local(const Body& b, double time, const std::vector<Mat>& joints) const {
    std::vector<Vec3> out;
    if (b.moves && b.kind == Body::Kind::Points) {
        const auto v = b.points.at(time);
        if (v && v->width == 3 && v->count() == b.rest.size()) {
            out.resize(b.rest.size());
            for (size_t i = 0; i < out.size(); ++i) out[i] = vectorOf(*v, i).cast<float>();
        }
    } else if (b.moves) out = solid(b.kind, sizesAt(b, time), b.axis);
    if (out.size() != b.rest.size()) out = b.rest;
    if (b.skeleton < 0) return out;
    const auto amounts = b.blends.empty() ? nullptr : skeletons[size_t(b.skeleton)].shapeWeights.at(time);
    for (const Blend& blend : b.blends) {
        const double w = amounts ? amounts->number(blend.channel) : 0;
        if (w == 0 || !std::isfinite(w)) continue;
        // Entre las dos formas más cercanas; en 0 está la original.
        std::vector<std::pair<double, const Target*>> stops{{0, nullptr}};
        for (const Target& one : blend.targets) stops.push_back({one.weight, &one});
        std::stable_sort(stops.begin(), stops.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        size_t k = 1;
        while (k + 1 < stops.size() && w > stops[k].first) ++k;
        const auto &low = stops[k - 1], &high = stops[k];
        const double u = high.first > low.first ? (w - low.first) / (high.first - low.first) : 1;
        const auto add = [&](const Target* one, double amount) {
            if (!one || amount == 0) return;
            for (size_t i = 0; i < one->offsets.size(); ++i) out[blend.points.empty() ? i : size_t(blend.points[i])] += one->offsets[i] * float(amount);
        };
        add(low.second, 1 - u);
        add(high.second, u);
    }
    if (!b.skinned) return out;
    std::vector<Eigen::Matrix4f> full;
    for (const Mat& j : joints) full.push_back((j * b.bind).cast<float>());
    parallelFor(out.size(), 1024, [&](size_t i) {
        Eigen::Vector4f sum = Eigen::Vector4f::Zero();
        const size_t first = b.rigid ? 0 : i * b.influences;
        for (size_t k = first; k < first + b.influences; ++k)
            if (b.weights[k] != 0) sum += full[size_t(b.joints[k])] * out[i].homogeneous() * b.weights[k];
        out[i] = sum.head<3>();
    });
    return out;
}

std::vector<Vec3> Scene::at(double time, bool all) const {
    const Placed placed = place(time);
    std::vector<std::vector<Mat>> joints;
    for (const Skeleton& s : skeletons) joints.push_back(bones(s, time));
    std::vector<std::vector<Vec3>> made(bodies.size());
    static const std::vector<Mat> none;
    parallelFor(bodies.size(), 1, [&](size_t i) {
        const Body& b = bodies[i];
        if (b.moves || b.skeleton >= 0) made[i] = local(b, time, b.skeleton >= 0 ? joints[size_t(b.skeleton)] : none);
    });
    std::vector<Vec3> out(pointCount);
    for (const Shape& s : shapes) {
        const Body& b = bodies[s.body];
        const auto& points = b.moves || b.skeleton >= 0 ? made[s.body] : b.rest;
        const Mat m = placed.matrix[s.node];
        const auto put = [&](size_t i) { out[s.base + i] = (m * points[i].cast<double>().homogeneous()).head<3>().cast<float>(); };
        if (all || placed.visible[s.shown]) parallelFor(points.size(), 4096, put);
        else if (!points.empty()) {
            put(0);
            std::fill_n(out.begin() + std::ptrdiff_t(s.base), points.size(), Vec3(out[s.base]));
        }
    }
    return out;
}

std::vector<Vec3> Scene::pose(size_t, double seconds) const { return at(firstCode + seconds * codesPerSecond, false); }

}  // namespace ff::formats::usd
