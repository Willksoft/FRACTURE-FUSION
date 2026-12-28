#include "formats/formats.h"

#include "ff/files.h"
#include "ff/texture.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numeric>
#include <map>
#include <set>
#include <tuple>

namespace ff::formats {
namespace {

/// Cierto si la imagen es azulada como un mapa de normales, y no gris como uno de relieve.
bool isNormalMap(int32_t id) {
    const auto t = textures::get(id);
    if (!t) return false;
    double sum[3] = {};
    const auto& rgba = t->image().rgba;
    for (size_t i = 0; i < rgba.size(); ++i)
        if (i % 4 < 3) sum[i % 4] += rgba[i];
    const double n = double(rgba.size()) / 4;
    return sum[2] / n > 180 && std::abs(sum[0] / n - 128) < 30 && std::abs(sum[1] / n - 128) < 30;
}

/// Lector de un archivo ya cargado en memoria, palabra a palabra.
class ObjParser {
public:
    ObjParser(std::string_view text, const std::filesystem::path& folder, const ImportOptions& options)
        : rest_(text), folder_(folder), options_(options) {}

    Parts parse() {
        int32_t material = -1;
        while (nextLine()) {
            const std::string_view word = nextWord();
            if (word == "v") out_.positions.push_back(readPoint());
            else if (word == "vt") images_.push_back(readUv());
            else if (word == "f") readFace(material);
            else if (word == "mtllib") readMaterials(restOfLine());
            else if (word == "usemtl") {
                const auto it = names_.find(restOfLine());
                material = it == names_.end() ? -1 : it->second;
            }
        }
        if (out_.positions.empty()) throw CookError("El archivo está vacío o no es un OBJ");
        for (size_t f = 0; f < faceLines_.size(); ++f)
            for (int32_t k = out_.starts[f]; k < out_.starts[f + 1]; ++k) {
                const auto check = [&](int32_t index, size_t count, const char* what) {
                    if (index >= 0 && size_t(index) >= count)
                        fail(faceLines_[f], std::string("la cara usa ") + what + std::to_string(index + 1) + ", pero solo hay " +
                                                std::to_string(count));
                };
                check(out_.vertices[size_t(k)], out_.positions.size(), "el punto ");
                check(uvs_[size_t(k)], images_.size(), "la coordenada de textura ");
            }
        if (!images_.empty())
            for (int32_t i : uvs_) out_.uvs.push_back(i < 0 ? kNoUv : images_[size_t(i)]);
        return std::move(out_);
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

    std::string restOfLine() {
        const size_t first = line_.find_first_not_of(" \t"), last = line_.find_last_not_of(" \t");
        return first == std::string_view::npos ? std::string() : std::string(line_.substr(first, last - first + 1));
    }

    /// Falso si la palabra no es un número que se pueda usar.
    bool readNumber(float& out) {
        std::string_view word = nextWord();
        if (!word.empty() && word.front() == '+') word.remove_prefix(1);
        // En doble precisión, para que un número diminuto no cuente como error.
        double value = 0;
        const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
        out = float(value);
        return !word.empty() && error == std::errc{} && end == word.data() + word.size() && std::isfinite(out);
    }

    Vec3 readPoint() {
        Vec3 p;
        for (int k = 0; k < 3; ++k)
            if (!readNumber(p[k])) fail(lineNumber_, "las coordenadas del punto no son tres números");
        return p;
    }

    Vec2 readUv() {
        Vec2 uv(0, 0);
        if (!readNumber(uv.x())) fail(lineNumber_, "la coordenada de textura no es un número");
        if (!readNumber(uv.y())) uv.y() = 0;  // la segunda es opcional
        return uv;
    }

    /// Lee un índice de una cara. Los negativos cuentan hacia atrás desde el último leído.
    int32_t readIndex(std::string_view digits, size_t count, std::string_view word) {
        int64_t index = 0;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), index);
        if (error == std::errc{} && end == digits.data() + digits.size() && index != 0 && index <= std::numeric_limits<int32_t>::max()) {
            if (index < 0) index += int64_t(count) + 1;
            if (index >= 1) return int32_t(index - 1);
        }
        fail(lineNumber_, "«" + std::string(word) + "» no es un punto válido");
    }

    void readFace(int32_t material) {
        const size_t first = out_.vertices.size();
        for (auto word = nextWord(); !word.empty() && word.front() != '#'; word = nextWord()) {
            // «punto/textura/normal»; la normal no hace falta.
            const size_t slash = word.find('/');
            out_.vertices.push_back(readIndex(word.substr(0, slash), out_.positions.size(), word));
            std::string_view image = slash == std::string_view::npos ? std::string_view() : word.substr(slash + 1);
            image = image.substr(0, image.find('/'));
            uvs_.push_back(image.empty() ? -1 : readIndex(image, images_.size(), word));
        }
        if (out_.vertices.size() - first < 3) fail(lineNumber_, "la cara tiene menos de tres puntos");
        out_.closeFace(material);
        faceLines_.push_back(lineNumber_);
    }

    void readMaterials(const std::string& name) {
        std::string text;
        needs(options_, folder_ / fromUtf8(name));
        try {
            text = readFile(folder_ / fromUtf8(name));
        } catch (const std::runtime_error&) {
            return warn(options_, "No se encuentra el archivo de materiales «" + name + "»");
        }
        ObjParser file(text, folder_, options_);
        // Solo nuestros archivos dan el relieve en metros. En los demás es una
        // fuerza sin unidad, y 1 es lo normal.
        const float reliefUnit = text.starts_with("# FRACTURE-FUSION") ? 1.f : 0.01f;
        Material* m = nullptr;
        Vec3 light = Vec3::Zero();
        const auto finish = [&] {
            if (!m || !(light.maxCoeff() > 0)) return;
            // La luz se guarda como color por intensidad.
            const float most = m->color.maxCoeff();
            m->emission = light.maxCoeff() / (most > 0.01f ? most : 1);
            if (!(most > 0.01f)) m->color = light / light.maxCoeff();
        };
        while (file.nextLine()) {
            const std::string_view word = file.nextWord();
            float value = 0;
            if (word == "newmtl") {
                finish();
                light = Vec3::Zero();
                names_[file.restOfLine()] = int32_t(out_.materials.size());
                m = &out_.materials.emplace_back();
            } else if (!m) continue;
            else if (word == "Kd" || word == "Ke") {
                Vec3 c;
                if (file.readNumber(c[0]) && file.readNumber(c[1]) && file.readNumber(c[2])) (word == "Kd" ? m->color : light) = c.cwiseMax(0.f);
            } else if (word == "Ns" && file.readNumber(value)) {
                if (!pbr_.contains(m - out_.materials.data())) m->roughness = std::sqrt(2 / (std::max(value, 0.f) + 2));
            } else if (word == "Pr" && file.readNumber(value)) {
                m->roughness = std::clamp(value, 0.f, 1.f);
                pbr_.insert(m - out_.materials.data());
            } else if (word == "Pm" && file.readNumber(value)) m->metal = std::clamp(value, 0.f, 1.f);
            else if (word == "d" && file.readNumber(value)) m->glass = std::clamp(1 - value, 0.f, 1.f);
            else if (word == "Tr" && file.readNumber(value)) m->glass = std::clamp(value, 0.f, 1.f);
            else if (word == "map_Kd") m->texture = file.readImage(nullptr);
            else if (word == "map_Pr") m->roughTexture = file.readImage(nullptr);
            else if (word == "map_Bump" || word == "map_bump" || word == "bump") {
                float strength = 0.01f / reliefUnit;
                m->bumpTexture = file.readImage(&strength);
                m->bump = strength * reliefUnit;
                if (isNormalMap(m->bumpTexture)) {
                    warn(options_, "Los mapas de normales no se usan; para dar relieve, pon una imagen de relieve en un nodo «Material»");
                    m->bumpTexture = 0;
                }
            }
        }
        finish();
    }

    /// Imagen de un material: opciones que empiezan por «-» y, al final, el archivo.
    int32_t readImage(float* bump) {
        for (std::string_view before = line_; ; before = line_) {
            const std::string_view word = nextWord();
            if (word.empty()) return 0;
            if (word.front() != '-') {
                line_ = before;
                break;
            }
            if (word == "-bm") {
                float value = 0;
                if (readNumber(value) && bump) *bump = value;
                continue;
            }
            const bool many = word == "-s" || word == "-o" || word == "-t" || word == "-mm";
            for (int k = 0; k < (many ? 3 : 1); ++k) {
                before = line_;
                const std::string_view v = nextWord();
                float ignored = 0;
                if (many && std::from_chars(v.data(), v.data() + v.size(), ignored).ec != std::errc{}) {
                    line_ = before;
                    break;
                }
            }
        }
        std::string name = restOfLine();
        std::replace(name.begin(), name.end(), '\\', '/');
        needs(options_, folder_ / fromUtf8(name));
        try {
            return textures::add(folder_ / fromUtf8(name));
        } catch (const std::runtime_error& e) {
            warn(options_, e.what());
            return 0;
        }
    }

    std::string_view rest_, line_;
    std::string joined_;
    size_t lineNumber_ = 0, continued_ = 0;
    std::filesystem::path folder_;
    const ImportOptions& options_;
    Parts out_;
    std::vector<Vec2> images_;
    std::vector<int32_t> uvs_;  ///< Número en `images_` de cada esquina, o -1.
    std::vector<size_t> faceLines_;
    std::map<std::string, int32_t> names_;
    std::set<ptrdiff_t> pbr_;  ///< Materiales con la rugosidad escrita tal cual.
};

}  // namespace

Parts readObj(std::string_view text, const std::filesystem::path& folder, const ImportOptions& options) {
    return ObjParser(text, folder, options).parse();
}

void writeObj(const Geometry& g, const std::filesystem::path& path) {
    const auto stem = [&](const char* ending) {
        auto file = path;
        file.replace_extension();
        file += ending;
        return file;
    };
    const Palette palette = paletteOf(g);
    std::string out = "# FRACTURE-FUSION\n";
    out.reserve(g.pointCount() * 40 + g.vertexCount() * 8);
    char buffer[64];
    const auto numberTo = [&](std::string& target, auto value) {
        const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, value);
        target.append(buffer, end);
    };
    if (palette.own) {
        std::string list = "# FRACTURE-FUSION\n";
        const auto line = [&](const char* name, std::initializer_list<float> values) {
            list += name;
            for (float v : values) list += ' ', numberTo(list, v);
            list += '\n';
        };
        std::map<int32_t, std::filesystem::path> saved;
        // Una imagen que venía dentro de otro archivo se guarda al lado, sin pisar ninguna distinta.
        const auto keep = [&](int32_t id, const std::string& bytes) {
            if (const auto it = saved.find(id); it != saved.end()) return it->second;
            const std::string ending = bytes.starts_with("\xff\xd8") ? ".jpg" : ".png";
            for (size_t k = saved.size() + 1;; ++k) {
                const auto file = stem(("_textura" + std::to_string(k) + ending).c_str());
                if (std::any_of(saved.begin(), saved.end(), [&](const auto& s) { return s.second == file.filename(); })) continue;
                std::error_code error;
                if (std::filesystem::exists(file, error)) {
                    if (std::filesystem::file_size(file, error) != bytes.size() || readFile(file) != bytes) continue;
                } else writeFileSafely(file, bytes);
                return saved[id] = file.filename();
            }
        };
        const auto image = [&](const std::string& name, int32_t id) {
            if (!id) return;
            const textures::Source source = textures::source(id);
            std::error_code error;
            std::filesystem::path file;
            if (source.path.empty()) {
                file = keep(id, source.bytes);
            } else {
                file = std::filesystem::relative(source.path, std::filesystem::absolute(path).parent_path(), error);
                if (error || file.empty()) file = source.path;
            }
            list += name + ' ' + toUtf8(file) + '\n';
        };
        for (size_t i = 0; i < palette.materials.size(); ++i) {
            const Material& m = palette.materials[i];
            list += "\nnewmtl material_" + std::to_string(i + 1) + '\n';
            line("Kd", {m.color.x(), m.color.y(), m.color.z()});
            if (m.emission > 0) line("Ke", {m.color.x() * m.emission, m.color.y() * m.emission, m.color.z() * m.emission});
            const float a = std::max(m.roughness, 0.03f);
            line("Ns", {std::max(2 / (a * a) - 2, 0.f)});
            line("Pr", {m.roughness});
            line("Pm", {m.metal});
            if (m.glass > 0) line("d", {1 - m.glass});
            image("map_Kd", m.texture);
            image("map_Pr", m.roughTexture);
            std::string bump = "map_Bump -bm ";
            numberTo(bump, m.bump);
            image(bump, m.bumpTexture);
        }
        writeFileSafely(stem(".mtl"), list);
        out += "mtllib " + toUtf8(stem(".mtl").filename()) + '\n';
    }
    const auto number = [&](auto value) {
        out.push_back(' ');
        numberTo(out, value);
    };
    for (const Vec3& p : g.positions()) {
        out += 'v';
        for (int k = 0; k < 3; ++k) number(p[k]);
        out += '\n';
    }
    const bool mapped = std::any_of(palette.materials.begin(), palette.materials.end(),
                                    [](const Material& m) { return m.texture || m.roughTexture || m.bumpTexture; });
    std::vector<int32_t> uvOf;
    if (mapped) {
        std::map<std::pair<float, float>, int32_t> known;
        for (const Vec2& uv : cornerUvs(g)) {
            const auto [it, isNew] = known.try_emplace({uv.x(), uv.y()}, int32_t(known.size() + 1));
            uvOf.push_back(it->second);
            if (!isNew) continue;
            out += "vt";
            number(uv.x());
            number(uv.y());
            out += '\n';
        }
    }

    const auto* piece = g.prims.find<int32_t>(attr::piece);
    const auto* inside = g.prims.find<int32_t>(attr::inside);
    const auto look = [&](size_t f) { return palette.own ? palette.ofPrim[f] : inside ? int32_t((*inside)[f] != 0) : -1; };
    std::vector<size_t> order(g.primCount());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (piece && (*piece)[a] != (*piece)[b]) return (*piece)[a] < (*piece)[b];
        return look(a) < look(b);
    });
    int32_t currentPiece = -1, current = -1;
    for (size_t f : order) {
        if (piece && (*piece)[f] != currentPiece) {
            currentPiece = (*piece)[f];
            current = -1;
            out += "o pieza_" + std::to_string(currentPiece) + '\n';
        }
        if (look(f) != current) {
            current = look(f);
            out += palette.own ? "usemtl material_" + std::to_string(current + 1) + '\n' : current ? "usemtl interior\n" : "usemtl exterior\n";
        }
        out += 'f';
        auto corner = size_t(g.primStarts()[f]);
        for (int32_t v : g.prim(f)) {
            number(v + 1);
            if (mapped) {
                out += '/';
                numberTo(out, uvOf[corner++]);
            }
        }
        out += '\n';
    }
    writeFileSafely(path, out);
}

}  // namespace ff::formats
