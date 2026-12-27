#include "ff/voronoi.h"

#include "ff/clip.h"
#include "ff/inside.h"
#include "ff/node_type.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace ff {
namespace {

/// Quita los puntos de corte que ocupan el mismo lugar que otro anterior.
std::vector<Vec3d> uniqueSites(std::span<const Vec3> sites, double tolerance) {
    std::vector<size_t> order(sites.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return sites[a].x() != sites[b].x() ? sites[a].x() < sites[b].x() : a < b;
    });
    std::vector<char> repeated(sites.size(), 0);
    for (size_t i = 0; i < order.size(); ++i)
        for (size_t j = i + 1; j < order.size() && sites[order[j]].x() - sites[order[i]].x() <= tolerance; ++j)
            if ((sites[order[j]] - sites[order[i]]).cast<double>().norm() <= tolerance)
                repeated[std::max(order[i], order[j])] = 1;
    std::vector<Vec3d> result;
    for (size_t i = 0; i < sites.size(); ++i)
        if (!repeated[i]) result.push_back(sites[i].cast<double>());
    return result;
}

/// Lo que queda de la malla en una celda, con sus caras asignadas a piezas.
struct Cell {
    ClipMesh mesh;
    std::vector<ClipMesh::Source> history;
    std::vector<int32_t> pieceOfTri;  ///< -1 si la cara se descarta.
    int32_t pieces = 0;
};

/// Recorta la malla con los planos que separan `site` de sus vecinos.
ClipMesh carveCell(const ClipMesh& whole, const std::vector<Vec3d>& sites, size_t index, bool closed,
                   Clipper& clipper, const std::stop_token& stop) {
    const Vec3d& site = sites[index];
    struct Neighbor {
        double distance2;
        size_t index;
        // Montículo con el más cercano arriba; el índice deshace los empates.
        bool operator<(const Neighbor& o) const {
            return distance2 != o.distance2 ? distance2 > o.distance2 : index > o.index;
        }
    };
    std::vector<Neighbor> neighbors;
    neighbors.reserve(sites.size());
    for (size_t j = 0; j < sites.size(); ++j)
        if (j != index) neighbors.push_back({(sites[j] - site).squaredNorm(), j});
    std::make_heap(neighbors.begin(), neighbors.end());

    const auto radius2 = [&](const ClipMesh& m) {
        double r = 0;
        for (const Vec3d& p : m.points) r = std::max(r, (p - site).squaredNorm());
        return r;
    };
    ClipMesh buffers[2];
    const ClipMesh* current = &whole;
    int target = 0;
    double reach2 = radius2(whole);
    while (!neighbors.empty()) {
        if (stop.stop_requested()) throw Cancelled{};
        const Neighbor nearest = neighbors.front();
        // El plano mediador está a media distancia: si la pieza no llega hasta
        // él, tampoco llegará a los de vecinos más lejanos.
        if (nearest.distance2 * 0.25 > reach2) break;
        std::pop_heap(neighbors.begin(), neighbors.end());
        neighbors.pop_back();

        const Vec3d& other = sites[nearest.index];
        Plane plane;
        plane.normal = (other - site) / std::sqrt(nearest.distance2);
        plane.offset = plane.normal.dot((site + other) * 0.5);
        if (!clipper.clip(*current, plane, closed, buffers[target])) continue;
        current = &buffers[target];
        target = 1 - target;
        if (current->tris.empty()) break;
        reach2 = radius2(*current);
    }
    return current == &whole ? whole : std::move(buffers[1 - target]);
}

/// Agrupa las caras en piezas y descarta los restos sin volumen que dejan los
/// planos que coinciden con una cara.
void assignPieces(Cell& cell, bool closed, bool splitIslands, double smallestVolume, double smallestArea) {
    const auto& points = cell.mesh.points;
    const auto& tris = cell.mesh.tris;
    std::vector<int32_t> parent(points.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&](int32_t i) {
        while (parent[size_t(i)] != i) i = parent[size_t(i)] = parent[size_t(parent[size_t(i)])];
        return i;
    };
    for (const auto& t : tris)
        for (size_t k = 1; k < 3; ++k) {
            const int32_t a = root(t[0]), b = root(t[k]);
            parent[size_t(std::max(a, b))] = std::min(a, b);
        }

    struct Island {
        double volume = 0, area = 0;
        int32_t piece = -1;
        int samplePoint = 0;
        std::vector<int32_t> tris;
    };
    std::vector<Island> islands;
    std::vector<int32_t> islandOf(points.size(), -1);
    for (size_t f = 0; f < tris.size(); ++f) {
        auto& id = islandOf[size_t(root(tris[f][0]))];
        if (id < 0) {
            id = int32_t(islands.size());
            islands.emplace_back().samplePoint = tris[f][0];
        }
        Island& island = islands[size_t(id)];
        island.tris.push_back(int32_t(f));
        const Vec3d origin = points[size_t(island.samplePoint)];
        const Vec3d a = points[size_t(tris[f][0])] - origin, b = points[size_t(tris[f][1])] - origin,
                    c = points[size_t(tris[f][2])] - origin;
        island.volume += a.dot(b.cross(c)) / 6;
        island.area += (b - a).cross(c - a).norm() / 2;
    }

    std::vector<Island*> solids, voids;
    for (Island& island : islands) {
        if (closed ? std::abs(island.volume) <= smallestVolume : island.area <= smallestArea) continue;
        (closed && island.volume < 0 ? voids : solids).push_back(&island);
    }
    if (solids.empty()) std::swap(solids, voids);
    for (Island* solid : solids) solid->piece = splitIslands ? cell.pieces++ : 0;
    if (!solids.empty()) cell.pieces = std::max(cell.pieces, 1);

    // Una superficie de volumen negativo es un hueco y pertenece a la pieza que lo rodea.
    for (Island* hole : voids) {
        const Island* owner = nullptr;
        if (solids.size() > 1)
            for (const Island* solid : solids) {
                TriMesh shell;
                shell.points = points;
                for (int32_t f : solid->tris) shell.tris.push_back(tris[size_t(f)]);
                if (InsideTester(std::move(shell)).contains(points[size_t(hole->samplePoint)]) &&
                    (!owner || solid->volume < owner->volume))
                    owner = solid;
            }
        if (!owner)
            owner = *std::max_element(solids.begin(), solids.end(),
                                      [](const Island* a, const Island* b) { return a->volume < b->volume; });
        hole->piece = owner->piece;
    }
    cell.pieceOfTri.assign(tris.size(), -1);
    for (const Island& island : islands)
        for (int32_t f : island.tris) cell.pieceOfTri[size_t(f)] = island.piece;
}

/// Valores de un atributo en los puntos de una celda, calculando los de los cortes.
template <class T>
void transferAttribute(const std::vector<T>& source, const Cell& cell, std::span<const int32_t> used, T* target) {
    std::vector<T> created;
    created.reserve(cell.history.size());
    const auto value = [&](int32_t origin) -> const T& {
        return size_t(origin) < source.size() ? source[size_t(origin)] : created[size_t(origin) - source.size()];
    };
    for (const auto& h : cell.history) {
        if constexpr (std::is_same_v<T, int32_t>)
            created.push_back(h.t < 0.5 ? value(h.a) : value(h.b));
        else
            created.push_back(T(value(h.a) * float(1 - h.t) + value(h.b) * float(h.t)));
    }
    for (size_t i = 0; i < used.size(); ++i) target[i] = value(cell.mesh.origin[size_t(used[i])]);
}

}  // namespace

Geometry voronoiFracture(const Geometry& geometry, std::span<const Vec3> rawSites, const FractureOptions& options,
                         std::stop_token stop) {
    TriMesh mesh = triangulate(geometry);
    if (mesh.tris.empty()) throw CookError("Hace falta una malla con caras");
    if (rawSites.empty()) throw CookError("No hay ningún punto de corte");
    const bool closed = isClosed(mesh.tris);
    const std::vector<Vec3d> sites = uniqueSites(rawSites, 1e-6 * double(geometry.bounds().diagonal()));

    const double smallestVolume = 1e-10 * std::abs(signedVolume(mesh.points, mesh.tris));
    double area = 0;
    for (const auto& t : mesh.tris)
        area += (mesh.points[size_t(t[1])] - mesh.points[size_t(t[0])])
                    .cross(mesh.points[size_t(t[2])] - mesh.points[size_t(t[0])]).norm() / 2;

    ClipMesh whole;
    whole.points = std::move(mesh.points);
    whole.tris = std::move(mesh.tris);
    whole.sourcePrim = std::move(mesh.sourcePrim);
    whole.origin.resize(whole.points.size());
    std::iota(whole.origin.begin(), whole.origin.end(), 0);

    std::vector<Cell> cells(sites.size());
    parallelFor(cells.size(), 1, [&](size_t i) {
        Clipper clipper(whole.points.size());
        cells[i].mesh = carveCell(whole, sites, i, closed, clipper, stop);
        cells[i].history = clipper.history();
        assignPieces(cells[i], closed, options.splitIslands, smallestVolume, 1e-10 * area);
    });

    // Dónde empieza cada celda en el resultado.
    struct Layout {
        std::vector<int32_t> usedPoints;     // puntos de la celda que aparecen en alguna cara
        std::vector<int32_t> pieceOfPoint;
        size_t firstPoint = 0, firstTri = 0, tris = 0;
        int32_t firstPiece = 0;
    };
    std::vector<Layout> layout(cells.size());
    size_t pointTotal = 0, triTotal = 0;
    int32_t pieceTotal = 0;
    for (size_t i = 0; i < cells.size(); ++i) {
        const Cell& cell = cells[i];
        Layout& l = layout[i];
        l.firstPoint = pointTotal;
        l.firstTri = triTotal;
        l.firstPiece = pieceTotal;
        std::vector<int32_t> piece(cell.mesh.points.size(), -1);
        for (size_t f = 0; f < cell.mesh.tris.size(); ++f) {
            if (cell.pieceOfTri[f] < 0) continue;
            ++l.tris;
            for (int v : cell.mesh.tris[f]) piece[size_t(v)] = cell.pieceOfTri[f];
        }
        for (size_t v = 0; v < piece.size(); ++v)
            if (piece[v] >= 0) {
                l.usedPoints.push_back(int32_t(v));
                l.pieceOfPoint.push_back(pieceTotal + piece[v]);
            }
        pointTotal += l.usedPoints.size();
        triTotal += l.tris;
        pieceTotal += cell.pieces;
    }
    if (pointTotal * 3 > size_t(std::numeric_limits<int32_t>::max()) ||
        triTotal * 3 > size_t(std::numeric_limits<int32_t>::max()))
        throw CookError("El resultado es demasiado grande");

    std::vector<Vec3> positions(pointTotal);
    std::vector<int32_t> starts(triTotal + 1), vertices(triTotal * 3), sourcePrim(triTotal), primPiece(triTotal),
        pointPiece(pointTotal);
    for (size_t f = 0; f < starts.size(); ++f) starts[f] = int32_t(3 * f);
    parallelFor(cells.size(), 8, [&](size_t i) {
        const Cell& cell = cells[i];
        const Layout& l = layout[i];
        std::vector<int32_t> newIndex(cell.mesh.points.size(), -1);
        for (size_t k = 0; k < l.usedPoints.size(); ++k) {
            const auto v = size_t(l.usedPoints[k]);
            newIndex[v] = int32_t(l.firstPoint + k);
            positions[l.firstPoint + k] = cell.mesh.points[v].cast<float>();
            pointPiece[l.firstPoint + k] = l.pieceOfPoint[k];
        }
        size_t out = l.firstTri;
        for (size_t f = 0; f < cell.mesh.tris.size(); ++f) {
            if (cell.pieceOfTri[f] < 0) continue;
            for (size_t k = 0; k < 3; ++k) vertices[3 * out + k] = newIndex[size_t(cell.mesh.tris[f][k])];
            sourcePrim[out] = cell.mesh.sourcePrim[f];
            primPiece[out] = l.firstPiece + cell.pieceOfTri[f];
            ++out;
        }
    });

    Geometry result = Geometry::fromPolygons(std::move(positions), std::move(starts), std::move(vertices));
    result.detail = geometry.detail;
    result.prims = geometry.prims.gather(sourcePrim);
    result.prims.edit<int32_t>(attr::piece) = std::move(primPiece);
    auto& inside = result.prims.edit<int32_t>(attr::inside);
    for (size_t f = 0; f < sourcePrim.size(); ++f)
        if (sourcePrim[f] < 0) inside[f] = 1;

    for (const std::string& name : geometry.points.names()) {
        if (name == attr::position || name == attr::piece) continue;
        std::visit(
            [&](const auto& source) {
                using T = typename std::decay_t<decltype(source)>::value_type;
                auto& target = result.points.edit<T>(name);
                parallelFor(cells.size(), 8, [&](size_t i) {
                    transferAttribute<T>(source, cells[i], layout[i].usedPoints, target.data() + layout[i].firstPoint);
                });
            },
            *geometry.points.data(name));
    }
    result.points.edit<int32_t>(attr::piece) = std::move(pointPiece);
    return result;
}

}  // namespace ff
