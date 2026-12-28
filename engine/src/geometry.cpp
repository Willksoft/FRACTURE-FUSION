#include "ff/geometry.h"

#include <stdexcept>

namespace ff {

Geometry::Geometry() {
    static const auto empty = std::make_shared<const Topology>();
    topology_ = empty;
    points.edit<Vec3>(attr::position);
    detail.resize(1);
}

Geometry Geometry::fromPolygons(std::vector<Vec3> positions, std::vector<int32_t> starts,
                                std::vector<int32_t> vertices) {
    Geometry g = fromPoints(std::move(positions));
    g.setTopology(std::move(starts), std::move(vertices));
    return g;
}

Geometry Geometry::fromPoints(std::vector<Vec3> positions) {
    Geometry g;
    g.points.resize(positions.size());
    g.editPositions() = std::move(positions);
    return g;
}

const std::vector<Vec3>& Geometry::positions() const {
    return *points.find<Vec3>(attr::position);
}

std::vector<Vec3>& Geometry::editPositions() {
    return points.edit<Vec3>(attr::position);
}

std::span<const int32_t> Geometry::prim(size_t index) const {
    const auto first = size_t(topology_->starts[index]), last = size_t(topology_->starts[index + 1]);
    return std::span(topology_->vertices).subspan(first, last - first);
}

void Geometry::setTopology(std::vector<int32_t> starts, std::vector<int32_t> vertices) {
    if (starts.empty() || starts.front() != 0 || starts.back() != int32_t(vertices.size()) ||
        !std::is_sorted(starts.begin(), starts.end()))
        throw std::invalid_argument("Los límites de las caras no son coherentes");
    for (int32_t v : vertices)
        if (v < 0 || size_t(v) >= pointCount())
            throw std::invalid_argument("Una cara usa un punto que no existe");
    prims.resize(starts.size() - 1);
    topology_ = std::make_shared<const Topology>(Topology{std::move(starts), std::move(vertices)});
}

void Geometry::append(const Geometry& other) {
    const auto pointOffset = int32_t(pointCount()), vertexOffset = int32_t(vertexCount());
    Topology merged = *topology_;
    merged.starts.reserve(merged.starts.size() + other.primCount());
    merged.vertices.reserve(merged.vertices.size() + other.vertexCount());
    const auto incoming = other.topology_;
    for (size_t i = 1; i < incoming->starts.size(); ++i)
        merged.starts.push_back(vertexOffset + incoming->starts[i]);
    for (int32_t v : incoming->vertices) merged.vertices.push_back(pointOffset + v);
    // Si solo una de las dos recuerda su posición original, la de la otra es la actual.
    const bool mine = points.has(attr::rest), theirs = other.points.has(attr::rest);
    if (theirs && !mine && pointCount() > 0) points.edit<Vec3>(attr::rest) = std::vector<Vec3>(positions());
    points.append(other.points);
    if (mine && !theirs) {
        const auto& from = other.positions();
        std::copy(from.begin(), from.end(), points.edit<Vec3>(attr::rest).begin() + pointOffset);
    }
    prims.append(other.prims);
    if (!picture) picture = other.picture;
    volumes.insert(volumes.end(), other.volumes.begin(), other.volumes.end());
    topology_ = std::make_shared<const Topology>(std::move(merged));
}

Bounds Geometry::bounds() const {
    Bounds b;
    for (const Vec3& p : positions()) b.expand(p);
    for (const auto& v : volumes) {
        b.expand(v->origin);
        b.expand(v->origin + v->extent());
    }
    return b;
}

size_t Geometry::byteSize() const {
    size_t smoke = 0;
    for (const auto& v : volumes) smoke += v->byteSize();
    return smoke + (picture ? picture->byteSize() : 0) + points.byteSize() + prims.byteSize() + detail.byteSize() +
           (topology_->starts.size() + topology_->vertices.size()) * sizeof(int32_t);
}

}  // namespace ff
