#include "ff/obj_io.h"

#include "ff/node_type.h"

#include <charconv>
#include <cmath>
#include <fstream>
#include <numeric>
#include <unordered_map>

namespace ff {
namespace {

std::string displayName(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string readFile(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::exists(path, error)) throw CookError("No existe el archivo «" + displayName(path) + "»");
    std::ifstream file(path, std::ios::binary);
    if (!std::filesystem::is_regular_file(path, error) || !file)
        throw CookError("No se puede leer «" + displayName(path) + "»");
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) throw CookError("No se puede leer «" + displayName(path) + "»");
    return text;
}

/// Lector de un archivo ya cargado en memoria, palabra a palabra.
class ObjParser {
public:
    explicit ObjParser(std::string_view text) : rest_(text) {}

    Geometry parse() {
        while (nextLine()) {
            const std::string_view word = nextWord();
            if (word == "v")
                readPoint();
            else if (word == "f")
                readFace();
        }
        if (points_.empty()) throw CookError("El archivo está vacío o no es un OBJ");
        for (size_t f = 0; f < faceLines_.size(); ++f)
            for (int32_t k = starts_[f]; k < starts_[f + 1]; ++k)
                if (size_t(vertices_[size_t(k)]) >= points_.size())
                    fail(faceLines_[f], "la cara usa el punto " + std::to_string(vertices_[size_t(k)] + 1) +
                                            ", pero solo hay " + std::to_string(points_.size()));
        return Geometry::fromPolygons(std::move(points_), std::move(starts_), std::move(vertices_));
    }

private:
    [[noreturn]] static void fail(size_t line, const std::string& what) {
        throw CookError("Línea " + std::to_string(line) + ": " + what);
    }

    bool nextLine() {
        if (rest_.empty()) return false;
        lineNumber_ += 1 + continued_;
        continued_ = 0;
        joined_.clear();
        for (;;) {
            const size_t end = rest_.find('\n');
            std::string_view piece = rest_.substr(0, end);
            rest_.remove_prefix(end == std::string_view::npos ? rest_.size() : end + 1);
            if (!piece.empty() && piece.back() == '\r') piece.remove_suffix(1);
            const bool more = !piece.empty() && piece.back() == '\\' && !rest_.empty();
            if (joined_.empty() && !more) {
                line_ = piece;
                return true;
            }
            // Una barra invertida al final une la línea con la siguiente.
            if (more) piece.remove_suffix(1);
            joined_.append(piece).push_back(' ');
            if (!more) {
                line_ = joined_;
                return true;
            }
            ++continued_;
        }
    }

    std::string_view nextWord() {
        const auto blank = [](char c) { return c == ' ' || c == '\t'; };
        while (!line_.empty() && blank(line_.front())) line_.remove_prefix(1);
        size_t n = 0;
        while (n < line_.size() && !blank(line_[n])) ++n;
        const auto word = line_.substr(0, n);
        line_.remove_prefix(n);
        return word;
    }

    void readPoint() {
        Vec3 p;
        for (int k = 0; k < 3; ++k) {
            std::string_view word = nextWord();
            if (!word.empty() && word.front() == '+') word.remove_prefix(1);
            // En doble precisión, para que un número diminuto no cuente como error.
            double value = 0;
            const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
            p[k] = float(value);
            if (word.empty() || error != std::errc{} || end != word.data() + word.size() || !std::isfinite(p[k]))
                fail(lineNumber_, "las coordenadas del punto no son tres números");
        }
        points_.push_back(p);
    }

    void readFace() {
        const size_t first = vertices_.size();
        for (auto word = nextWord(); !word.empty() && word.front() != '#'; word = nextWord()) {
            // De «punto/textura/normal» solo hace falta el punto.
            const auto digits = word.substr(0, word.find('/'));
            int64_t index = 0;
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), index);
            if (error != std::errc{} || end != digits.data() + digits.size() || index == 0 ||
                index > std::numeric_limits<int32_t>::max())
                fail(lineNumber_, "«" + std::string(word) + "» no es un punto válido");
            // Los índices negativos cuentan hacia atrás desde el último punto leído.
            if (index < 0) index += int64_t(points_.size()) + 1;
            if (index < 1) fail(lineNumber_, "«" + std::string(word) + "» no es un punto válido");
            vertices_.push_back(int32_t(index - 1));
        }
        if (vertices_.size() - first < 3) fail(lineNumber_, "la cara tiene menos de tres puntos");
        starts_.push_back(int32_t(vertices_.size()));
        faceLines_.push_back(lineNumber_);
    }

    std::string_view rest_, line_;
    std::string joined_;
    size_t lineNumber_ = 0, continued_ = 0;
    std::vector<Vec3> points_;
    std::vector<int32_t> starts_{0}, vertices_;
    std::vector<size_t> faceLines_;
};

/// Une los puntos que están prácticamente en el mismo lugar y descarta los que
/// no usa ninguna cara.
Geometry weld(const Geometry& g) {
    if (g.primCount() == 0) return g;
    const double tolerance = std::max(1e-6 * double(g.bounds().diagonal()), 1e-30);
    const Vec3d origin = g.bounds().min.cast<double>();
    using Cell = Eigen::Matrix<int64_t, 3, 1>;
    const auto hash = [](const Cell& c) {
        return uint64_t(c.x()) * 0x9e3779b97f4a7c15ull ^ uint64_t(c.y()) * 0xc2b2ae3d27d4eb4full ^
               uint64_t(c.z()) * 0x165667b19e3779f9ull;
    };
    // Celdas del doble de la tolerancia: dos puntos cercanos están en la misma o en una contigua.
    std::unordered_multimap<uint64_t, int32_t> grid;
    grid.reserve(g.pointCount());
    std::vector<int32_t> target(g.pointCount(), -1), kept;
    const auto& points = g.positions();
    const auto representative = [&](int32_t i) {
        if (target[size_t(i)] >= 0) return target[size_t(i)];
        const Vec3d local = (points[size_t(i)].cast<double>() - origin) / (2 * tolerance);
        const Cell cell(int64_t(std::floor(local.x())), int64_t(std::floor(local.y())), int64_t(std::floor(local.z())));
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const auto [first, last] = grid.equal_range(hash(cell + Cell(dx, dy, dz)));
                    for (auto it = first; it != last; ++it)
                        if ((points[size_t(kept[size_t(it->second)])] - points[size_t(i)]).cast<double>().norm() <= tolerance)
                            return target[size_t(i)] = it->second;
                }
        const auto index = int32_t(kept.size());
        kept.push_back(i);
        grid.emplace(hash(cell), index);
        return target[size_t(i)] = index;
    };

    std::vector<int32_t> starts{0}, vertices, face;
    for (size_t f = 0; f < g.primCount(); ++f) {
        face.clear();
        for (int32_t v : g.prim(f))
            if (const int32_t r = representative(v); face.empty() || face.back() != r) face.push_back(r);
        while (face.size() > 1 && face.front() == face.back()) face.pop_back();
        if (face.size() < 3) continue;  // la cara se ha reducido a una línea
        vertices.insert(vertices.end(), face.begin(), face.end());
        starts.push_back(int32_t(vertices.size()));
    }
    std::vector<Vec3> positions;
    positions.reserve(kept.size());
    for (int32_t i : kept) positions.push_back(points[size_t(i)]);
    return Geometry::fromPolygons(std::move(positions), std::move(starts), std::move(vertices));
}

}  // namespace

Geometry loadObj(const std::filesystem::path& path, const ObjOptions& options) {
    const std::string text = readFile(path);
    Geometry g = ObjParser(text).parse();
    if (options.weld) g = weld(g);
    if (options.fit) {
        const Bounds b = g.bounds();
        const float largest = b.size().maxCoeff();
        const float scale = largest > 0 ? 2.0f / largest : 1.0f;
        const Vec3 center = b.center();
        for (Vec3& p : g.editPositions()) p = (p - center) * scale;
    }
    return g;
}

void saveObj(const Geometry& g, const std::filesystem::path& path) {
    std::string out = "# FRACTURE-FUSION\n";
    out.reserve(g.pointCount() * 40 + g.vertexCount() * 8);
    char buffer[64];
    const auto number = [&](auto value) {
        const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, value);
        out.push_back(' ');
        out.append(buffer, end);
    };
    for (const Vec3& p : g.positions()) {
        out += 'v';
        for (int k = 0; k < 3; ++k) number(p[k]);
        out += '\n';
    }

    const auto* piece = g.prims.find<int32_t>(attr::piece);
    const auto* inside = g.prims.find<int32_t>(attr::inside);
    std::vector<size_t> order(g.primCount());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (piece && (*piece)[a] != (*piece)[b]) return (*piece)[a] < (*piece)[b];
        return inside && (*inside)[a] < (*inside)[b];
    });
    int32_t currentPiece = -1;
    int currentSide = -1;
    for (size_t f : order) {
        if (piece && (*piece)[f] != currentPiece) {
            currentPiece = (*piece)[f];
            currentSide = -1;
            out += "o pieza_" + std::to_string(currentPiece) + '\n';
        }
        if (inside && (*inside)[f] != currentSide) {
            currentSide = (*inside)[f];
            out += currentSide ? "usemtl interior\n" : "usemtl exterior\n";
        }
        out += 'f';
        for (int32_t v : g.prim(f)) number(v + 1);
        out += '\n';
    }

    // Se escribe aparte y se renombra al final: si algo falla, no se estropea el archivo anterior.
    auto temporary = path;
    temporary += ".tmp";
    std::error_code error;
    {
        std::ofstream file(temporary, std::ios::binary);
        file.write(out.data(), std::streamsize(out.size()));
        file.close();
        if (!file) {
            std::filesystem::remove(temporary, error);
            throw CookError("No se puede escribir en «" + displayName(path) + "»");
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw CookError("No se puede escribir en «" + displayName(path) + "»");
    }
}

}  // namespace ff
