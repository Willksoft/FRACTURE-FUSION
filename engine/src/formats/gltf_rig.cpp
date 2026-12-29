#include "formats/gltf_rig.h"

#include "parallel.h"

#include <algorithm>
#include <cmath>

namespace ff::formats {

void GltfRig::Channel::sample(double t, double* out) const {
    const size_t block = mode == Mode::Cubic ? 3 * width : width;
    const auto after = size_t(std::upper_bound(times.begin(), times.end(), t) - times.begin());
    const size_t i = after == 0 ? 0 : after - 1, j = std::min(after, times.size() - 1);
    const double* a = &values[i * block];
    const double* b = &values[j * block];
    const double span = times[j] - times[i];
    const double u = span > 0 ? std::clamp((t - times[i]) / span, 0., 1.) : 0;
    if (mode == Mode::Cubic) {
        // Cada clave guarda la pendiente de entrada, el valor y la de salida.
        const double u2 = u * u, u3 = u2 * u;
        for (size_t k = 0; k < width; ++k)
            out[k] = (2 * u3 - 3 * u2 + 1) * a[width + k] + (u3 - 2 * u2 + u) * span * a[2 * width + k] + (3 * u2 - 2 * u3) * b[width + k] + (u3 - u2) * span * b[k];
    } else if (mode == Mode::Step) {
        std::copy(a, a + width, out);
    } else if (path == Path::Turn) {
        const Eigen::Quaterniond q = Eigen::Quaterniond(a[3], a[0], a[1], a[2]).slerp(u, Eigen::Quaterniond(b[3], b[0], b[1], b[2]));
        for (size_t k = 0; k < 4; ++k) out[k] = q.coeffs()[Eigen::Index(k)];
    } else {
        for (size_t k = 0; k < width; ++k) out[k] = a[k] + (b[k] - a[k]) * u;
    }
}

void GltfRig::sortNodes() {
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].parent < 0) order.push_back(i);
    for (size_t k = 0; k < order.size(); ++k)
        for (size_t child : nodes[order[k]].children) order.push_back(child);
    if (order.size() != nodes.size()) throw CookError("El archivo GLTF está dañado: hay objetos que cuelgan de sí mismos");
}

std::vector<Eigen::Matrix4d> GltfRig::places(const std::vector<Node>& posed) const {
    std::vector<Eigen::Matrix4d> out(posed.size());
    for (size_t i : order) {
        const Node& n = posed[i];
        Eigen::Matrix4d local = n.matrix;
        if (!n.fixed) {
            Eigen::Affine3d t = Eigen::Affine3d::Identity();
            t.translate(n.move);
            if (n.turn.norm() > 1e-9) t.rotate(n.turn.normalized());
            t.scale(n.scale);
            local = t.matrix();
        }
        out[i] = n.parent < 0 ? local : Eigen::Matrix4d(out[size_t(n.parent)] * local);
    }
    return out;
}

std::vector<Vec3> GltfRig::pose(size_t clip, double seconds) const {
    std::vector<Node> posed = nodes;
    if (clip < animations.size())
        for (const Channel& c : animations[clip]) {
            Node& n = posed[c.node];
            if (c.path == Channel::Path::Weights) {
                n.weights.resize(c.width);
                c.sample(seconds, n.weights.data());
                continue;
            }
            double v[4] = {};
            c.sample(seconds, v);
            if (c.path == Channel::Path::Move) n.move = Vec3d(v[0], v[1], v[2]);
            else if (c.path == Channel::Path::Scale) n.scale = Vec3d(v[0], v[1], v[2]);
            else n.turn = Eigen::Quaterniond(v[3], v[0], v[1], v[2]);
        }
    return shaped(posed);
}

std::vector<Vec3> GltfRig::shaped(const std::vector<Node>& posed) const {
    const std::vector<Eigen::Matrix4d> place = places(posed);
    std::vector<Vec3> out(pointCount);
    for (const Piece& p : pieces) {
        std::vector<Eigen::Matrix4f> bones;
        if (p.skin >= 0) {
            const Skin& s = skins[size_t(p.skin)];
            for (size_t j = 0; j < s.joints.size(); ++j) bones.push_back((place[s.joints[j]] * s.inverse[j]).cast<float>());
        } else {
            bones.push_back(place[p.node].cast<float>());
        }
        const std::vector<double>& amounts = posed[p.node].weights;
        parallelFor(p.points.size(), 1024, [&](size_t i) {
            Vec3 q = p.points[i];
            for (size_t s = 0; s < std::min(amounts.size(), p.shapes.size()); ++s) q += p.shapes[s][i] * float(amounts[s]);
            Eigen::Vector4f sum = Eigen::Vector4f::Zero();
            if (p.skin < 0) sum = bones[0] * q.homogeneous();
            else
                for (size_t k = i * p.influences; k < (i + 1) * p.influences; ++k)
                    if (p.weights[k] > 0) sum += bones[p.joints[k]] * q.homogeneous() * p.weights[k];
            out[p.base + i] = sum.head<3>();
        });
    }
    return out;
}

}  // namespace ff::formats
