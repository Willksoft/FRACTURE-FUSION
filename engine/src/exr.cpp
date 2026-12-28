#include "exr.h"

#include <tinyexr.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace ff {
namespace {

/// Canales de un archivo, buscados por su nombre.
class Channels {
public:
    explicit Channels(const EXRHeader& header) : header_(header) {}

    /// Número del canal con ese nombre exacto, sin mirar mayúsculas, o -1.
    int exact(std::string_view name) const {
        for (int i = 0; i < header_.num_channels; ++i)
            if (same(header_.channels[i].name, name)) return i;
        return -1;
    }
    /// Lo mismo, o el primero que acaba así, como «ViewLayer.Combined.R».
    int find(std::string_view name) const {
        if (const int i = exact(name); i >= 0) return i;
        for (int i = 0; i < header_.num_channels; ++i) {
            const std::string_view full = header_.channels[i].name;
            if (full.size() > name.size() && full[full.size() - name.size() - 1] == '.' && same(full.substr(full.size() - name.size()), name)) return i;
        }
        return -1;
    }
    /// Lo que va delante de la última parte del nombre, con el punto.
    std::string layerOf(int channel) const {
        const std::string full = header_.channels[channel].name;
        return full.substr(0, full.rfind('.') + 1);
    }

private:
    static bool same(std::string_view a, std::string_view b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y)); });
    }
    const EXRHeader& header_;
};

struct File {
    EXRHeader header;
    EXRImage image;
    File() {
        InitEXRHeader(&header);
        InitEXRImage(&image);
    }
    ~File() {
        FreeEXRImage(&image);
        FreeEXRHeader(&header);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
};

}  // namespace

Picture decodeExr(std::string_view bytes, const std::string& name) {
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    const auto check = [&](int result, const char* error = nullptr) {
        std::string reason = error ? error : "";
        if (error) FreeEXRErrorMessage(error);
        if (result == TINYEXR_SUCCESS) return;
        throw std::runtime_error("«" + name + "» no se puede leer" + (reason.empty() ? "" : " (" + reason + ")"));
    };
    EXRVersion version;
    check(ParseEXRVersionFromMemory(&version, data, bytes.size()));
    if (version.multipart || version.non_image) throw std::runtime_error("«" + name + "» tiene varias partes o datos profundos, que no se pueden leer");
    File f;
    const char* error = nullptr;
    int result = ParseEXRHeaderFromMemory(&f.header, &version, data, bytes.size(), &error);
    check(result, error);
    const auto extent = [](const EXRBox2i& b) {
        return std::pair(int64_t(b.max_x) - b.min_x + 1, int64_t(b.max_y) - b.min_y + 1);
    };
    // El tamaño se comprueba antes de reservar memoria: un archivo dañado puede pedir cualquier cosa.
    const auto [dw, dh] = extent(f.header.data_window);
    const auto [w, h] = extent(f.header.display_window);
    for (const int64_t side : {dw, dh, w, h})
        if (side < 1 || side > Picture::kMaxSide) throw std::runtime_error("«" + name + "» tiene un tamaño imposible");
    if (dw * dh > (int64_t(1) << 26) || f.header.num_channels > 256) throw std::runtime_error("«" + name + "» es demasiado grande");
    for (int i = 0; i < f.header.num_channels; ++i)
        if (f.header.pixel_types[i] != TINYEXR_PIXELTYPE_UINT) f.header.requested_pixel_types[i] = TINYEXR_PIXELTYPE_FLOAT;
    error = nullptr;
    result = LoadEXRImageFromMemory(&f.image, &f.header, data, bytes.size(), &error);
    // Cuando falla, la biblioteca ya ha liberado la imagen, pero no borra los punteros.
    if (result != TINYEXR_SUCCESS) InitEXRImage(&f.image);
    check(result, error);

    const auto rows = [&](int channel, auto&& put) {
        const auto value = [&](const unsigned char* const* images, size_t i) {
            if (f.header.pixel_types[channel] == TINYEXR_PIXELTYPE_UINT) {
                uint32_t v;
                std::memcpy(&v, images[channel] + 4 * i, 4);
                return float(v);
            }
            float v;
            std::memcpy(&v, images[channel] + 4 * i, 4);
            return v;
        };
        // Lo que se guarda puede ser solo un trozo de lo que se ve, o sobresalir.
        const int64_t left = int64_t(f.header.data_window.min_x) - f.header.display_window.min_x, top = int64_t(f.header.data_window.min_y) - f.header.display_window.min_y;
        const auto copy = [&](const unsigned char* const* images, int64_t x0, int64_t y0, int64_t width, int64_t height, int64_t stride) {
            for (int64_t y = 0; y < height; ++y)
                for (int64_t x = 0; x < width; ++x) {
                    const int64_t u = left + x0 + x, v = top + y0 + y;
                    if (u >= 0 && v >= 0 && u < w && v < h) put(size_t(v * w + u), value(images, size_t(y * stride + x)));
                }
        };
        if (f.image.images) copy(f.image.images, 0, 0, f.image.width, f.image.height, f.image.width);
        for (int t = 0; f.image.tiles && t < f.image.num_tiles; ++t) {
            const EXRTile& tile = f.image.tiles[t];
            if (tile.level_x == 0 && tile.level_y == 0)
                copy(tile.images, int64_t(tile.offset_x) * f.header.tile_size_x, int64_t(tile.offset_y) * f.header.tile_size_y, tile.width, tile.height, f.header.tile_size_x);
        }
    };

    Picture out{int(w), int(h)};
    const Channels channels(f.header);
    const auto color = [&](int channel, int k) {
        rows(channel, [&](size_t i, float v) { out.color[i][k] = std::isfinite(v) ? v : 0; });
    };
    const int red = channels.find("R"), gray = red < 0 ? channels.find("Y") : -1;
    int alpha = -1;
    if (red >= 0) {
        const std::string layer = channels.layerOf(red);
        color(red, 0);
        if (const int c = channels.exact(layer + "G"); c >= 0) color(c, 1);
        if (const int c = channels.exact(layer + "B"); c >= 0) color(c, 2);
        alpha = channels.exact(layer + "A");
    } else if (gray >= 0) {
        for (int k = 0; k < 3; ++k) color(gray, k);
        alpha = channels.exact(channels.layerOf(gray) + "A");
    }
    if (alpha >= 0) color(alpha, 3);
    else if (red >= 0 || gray >= 0) rows(red >= 0 ? red : gray, [&](size_t i, float) { out.color[i][3] = 1; });

    int z = channels.exact("Z");
    for (const char* name : {"Depth.Z", "Depth.V"})
        if (z < 0) z = channels.find(name);
    if (z >= 0) {
        out.depth.assign(out.color.size(), std::numeric_limits<float>::infinity());
        // Otros programas ponen un número enorme donde no hay nada.
        rows(z, [&](size_t i, float v) { out.depth[i] = v > 0 && v < 1e9f ? v : std::numeric_limits<float>::infinity(); });
    }
    for (const std::string layer : {"N", "Normal"}) {
        const int axis[3] = {channels.find(layer + ".X"), channels.find(layer + ".Y"), channels.find(layer + ".Z")};
        if (!out.normal.empty() || axis[0] < 0 || axis[1] < 0 || axis[2] < 0) continue;
        out.normal.assign(out.color.size(), Vec3::Zero());
        for (int k = 0; k < 3; ++k) rows(axis[k], [&](size_t i, float v) { out.normal[i][k] = std::isfinite(v) ? v : 0; });
    }
    if (red < 0 && gray < 0 && out.depth.empty() && out.normal.empty()) throw std::runtime_error("«" + name + "» no tiene ningún canal que se pueda usar");
    return out;
}

std::string encodeExr(const Picture& p) {
    struct Plane {
        std::string name;
        int type;
        std::vector<float> values;
    };
    std::vector<Plane> planes;
    const size_t n = p.color.size();
    const auto add = [&](std::string name, int type, auto&& at) {
        Plane plane{std::move(name), type, std::vector<float>(n)};
        for (size_t i = 0; i < n; ++i) plane.values[i] = at(i);
        planes.push_back(std::move(plane));
    };
    // El formato exige los canales por orden alfabético.
    constexpr std::pair<const char*, int> rgba[] = {{"A", 3}, {"B", 2}, {"G", 1}, {"R", 0}};
    for (const auto& [name, k] : rgba) add(name, TINYEXR_PIXELTYPE_HALF, [&, k = k](size_t i) { return std::clamp(p.color[i][k], -65504.f, 65504.f); });
    if (p.normal.size() == n)
        for (int k = 0; k < 3; ++k) add(std::string("N.") + "XYZ"[k], TINYEXR_PIXELTYPE_HALF, [&](size_t i) { return p.normal[i][k]; });
    if (p.depth.size() == n) add("Z", TINYEXR_PIXELTYPE_FLOAT, [&](size_t i) { return p.depth[i]; });

    // Esta memoria es nuestra, así que no se libera con FreeEXRHeader.
    EXRHeader header;
    EXRImage image;
    InitEXRHeader(&header);
    InitEXRImage(&image);
    std::vector<EXRChannelInfo> info(planes.size());
    std::vector<int> given(planes.size(), TINYEXR_PIXELTYPE_FLOAT), wanted;
    std::vector<unsigned char*> data;
    for (size_t i = 0; i < planes.size(); ++i) {
        std::memset(&info[i], 0, sizeof info[i]);
        std::memcpy(info[i].name, planes[i].name.data(), planes[i].name.size());
        wanted.push_back(planes[i].type);
        data.push_back(reinterpret_cast<unsigned char*>(planes[i].values.data()));
    }
    header.num_channels = image.num_channels = int(planes.size());
    header.channels = info.data();
    header.pixel_types = given.data();
    header.requested_pixel_types = wanted.data();
    header.compression_type = p.width < 16 || p.height < 16 ? TINYEXR_COMPRESSIONTYPE_NONE : TINYEXR_COMPRESSIONTYPE_ZIP;
    image.images = data.data();
    image.width = p.width;
    image.height = p.height;
    unsigned char* memory = nullptr;
    const char* error = nullptr;
    const size_t size = SaveEXRImageToMemory(&image, &header, &memory, &error);
    const std::unique_ptr<unsigned char, void (*)(void*)> owned(memory, std::free);
    if (size == 0) {
        const std::string reason = error ? error : "";
        if (error) FreeEXRErrorMessage(error);
        throw std::runtime_error("No se ha podido codificar la imagen EXR: " + reason);
    }
    return std::string(reinterpret_cast<const char*>(memory), size);
}

}  // namespace ff
