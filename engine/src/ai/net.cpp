#include "ai/net.h"

#include "ai/multiply.h"

#include "ff/files.h"
#include "parallel.h"

#include <Eigen/Dense>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace ff::ai {
namespace {

constexpr const char* kDamaged = "El modelo de IA está dañado";

using Matrix = Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

std::vector<std::string_view> wordsOf(std::string_view line) {
    std::vector<std::string_view> out;
    while (!line.empty()) {
        const size_t n = std::min(line.find(' '), line.size());
        if (n) out.push_back(line.substr(0, n));
        line.remove_prefix(std::min(n + 1, line.size()));
    }
    return out;
}

int numberOf(std::string_view word, int low, int high) {
    int v = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), v);
    if (error != std::errc() || end != word.data() + word.size() || v < low || v > high) throw std::runtime_error(kDamaged);
    return v;
}

/// Donde empieza a mirar el filtro. Al reducir a la mitad, el relleno es el de TensorFlow.
int before(int size, int gap, int stride) { return stride == 1 ? size / 2 * gap : size / 2 - 1; }

/// Fila de `count` puntos leídos de `from` desde la columna `x`, con ceros fuera.
void copyRow(const float* from, int width, int x, int stride, int count, float* to) {
    if (stride == 1) {
        const int left = std::clamp(-x, 0, count), right = std::clamp(width - x, left, count);
        std::fill(to, to + left, 0.f);
        if (right > left) std::memcpy(to + left, from + x + left, size_t(right - left) * sizeof(float));
        std::fill(to + right, to + count, 0.f);
    } else
        for (int i = 0; i < count; ++i, x += stride) to[i] = x >= 0 && x < width ? from[x] : 0.f;
}

/// Filtro cuadrado sobre todos los canales a la vez. Los bordes se completan con ceros.
Tensor convolve(const Tensor& in, int channels, int size, int gap, int stride, const std::vector<float>& weights, const std::vector<float>& bias, std::stop_token stop) {
    Tensor out(channels, (in.height + stride - 1) / stride, (in.width + stride - 1) / stride);
    const int perPoint = in.channels * size * size, reach = before(size, gap, stride);
    const Eigen::Map<const Matrix> filter(weights.data(), channels, perPoint);
    constexpr int kBlock = 256;  // puntos que se multiplican juntos: caben en la caché
    const size_t area = out.area(), blocks = (area + kBlock - 1) / kBlock;
    parallelFor(blocks, 1, [&](size_t b) {
        if (stop.stop_requested()) return;
        const size_t first = b * kBlock, last = std::min(area, first + kBlock);
        const auto n = Eigen::Index(last - first);
        thread_local Matrix patch, result;
        patch.resize(perPoint, n);
        // Cada fila es un punto del filtro: la imagen desplazada, a trozos seguidos.
        for (int c = 0, row = 0; c < in.channels; ++c)
            for (int j = 0; j < size; ++j)
                for (int i = 0; i < size; ++i, ++row) {
                    float* to = patch.row(row).data();
                    for (size_t at = first; at < last;) {
                        const int y = int(at / size_t(out.width)), x = int(at % size_t(out.width));
                        const int count = int(std::min(last - at, size_t(out.width - x)));
                        const int sy = y * stride + j * gap - reach;
                        if (sy < 0 || sy >= in.height) std::fill(to, to + count, 0.f);
                        else copyRow(in.plane(c) + size_t(sy) * size_t(in.width), in.width, x * stride + i * gap - reach, stride, count, to);
                        to += count;
                        at += size_t(count);
                    }
                }
        if (fastMultiply()) {
            result.resize(channels, n);
            multiply(weights.data(), patch.data(), result.data(), channels, perPoint, int(n));
        } else result.noalias() = filter * patch;
        for (int c = 0; c < channels; ++c) {
            float* to = out.plane(c) + first;
            const float* from = result.row(c).data();
            for (Eigen::Index i = 0; i < n; ++i) to[i] = from[i] + bias[size_t(c)];
        }
    });
    return out;
}

/// Un filtro para cada canal, sin mezclarlos.
Tensor convolveAlone(const Tensor& in, int size, int gap, int stride, const std::vector<float>& weights, const std::vector<float>& bias) {
    Tensor out(in.channels, (in.height + stride - 1) / stride, (in.width + stride - 1) / stride);
    const int reach = before(size, gap, stride);
    parallelFor(size_t(in.channels), 1, [&](size_t c) {
        thread_local std::vector<float> line;
        line.resize(size_t(out.width));
        const float* filter = weights.data() + c * size_t(size * size);
        float* to = out.plane(int(c));
        std::fill(to, to + out.area(), bias[c]);
        for (int y = 0; y < out.height; ++y, to += out.width)
            for (int j = 0; j < size; ++j) {
                const int sy = y * stride + j * gap - reach;
                if (sy < 0 || sy >= in.height) continue;
                for (int i = 0; i < size; ++i) {
                    copyRow(in.plane(int(c)) + size_t(sy) * size_t(in.width), in.width, i * gap - reach, stride, out.width, line.data());
                    const float w = filter[j * size + i];
                    for (int x = 0; x < out.width; ++x) to[x] += w * line[size_t(x)];
                }
            }
    });
    return out;
}

Tensor halve(const Tensor& in) {
    Tensor out(in.channels, (in.height + 1) / 2, (in.width + 1) / 2);
    parallelFor(size_t(in.channels), 1, [&](size_t c) {
        const float* from = in.plane(int(c));
        float* to = out.plane(int(c));
        for (int y = 0; y < out.height; ++y)
            for (int x = 0; x < out.width; ++x) {
                const int y1 = std::min(2 * y + 1, in.height - 1), x1 = std::min(2 * x + 1, in.width - 1);
                const auto at = [&](int j, int i) { return from[size_t(j) * size_t(in.width) + size_t(i)]; };
                *to++ = std::max({at(2 * y, 2 * x), at(2 * y, x1), at(y1, 2 * x), at(y1, x1)});
            }
    });
    return out;
}

struct Between {
    int a, b;
    float mix;
};
/// `centered`: los puntos se comparan por su centro; si no, por su esquina.
std::vector<Between> between(int from, int to, bool centered) {
    std::vector<Between> out;
    for (int i = 0; i < to; ++i) {
        const float at = to > 1 ? std::clamp(centered ? (float(i) + 0.5f) * float(from) / float(to) - 0.5f : float(i) * float(from) / float(to), 0.f, float(from - 1)) : 0;
        const int a = int(at);
        out.push_back({a, std::min(a + 1, from - 1), at - float(a)});
    }
    return out;
}

Tensor resized(const Tensor& in, int height, int width, bool centered) {
    Tensor out(in.channels, height, width);
    const auto rows = between(in.height, height, centered), columns = between(in.width, width, centered);
    parallelFor(size_t(in.channels), 1, [&](size_t c) {
        const float* from = in.plane(int(c));
        float* to = out.plane(int(c));
        for (const auto& r : rows) {
            const float *a = from + size_t(r.a) * size_t(in.width), *b = from + size_t(r.b) * size_t(in.width);
            for (const auto& k : columns) {
                const float up = a[k.a] + (a[k.b] - a[k.a]) * k.mix, down = b[k.a] + (b[k.b] - b[k.a]) * k.mix;
                *to++ = up + (down - up) * r.mix;
            }
        }
    });
    return out;
}

template <class F>
Tensor each(Tensor t, F&& f) {
    parallelFor(size_t(t.channels), 1, [&](size_t c) {
        float* p = t.plane(int(c));
        for (size_t i = 0; i < t.area(); ++i) p[i] = f(p[i], c);
    });
    return t;
}

std::filesystem::path programFolder() {
    std::error_code error;
#ifdef _WIN32
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, name.data(), DWORD(name.size())));
    return std::filesystem::path(name).parent_path();
#elif defined(__APPLE__)
    char name[4096];
    uint32_t size = sizeof name;
    return _NSGetExecutablePath(name, &size) == 0 ? std::filesystem::canonical(name, error).parent_path() : std::filesystem::path();
#else
    return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
}

}  // namespace

Net::Net(std::string_view file) {
    const auto line = [&] {
        const size_t end = file.find('\n');
        if (end == std::string_view::npos || end > 4096) throw std::runtime_error(kDamaged);
        const auto out = file.substr(0, end);
        file.remove_prefix(end + 1);
        return out;
    };
    if (!file.starts_with("FFIA 1\n")) throw std::runtime_error("No es un modelo de IA de Fracture Fusion");
    line();
    std::map<std::string, int, std::less<>> known;
    int result = -1;
    size_t total = 0;
    for (;;) {
        const auto w = wordsOf(line());
        if (w.size() < 2) throw std::runtime_error(kDamaged);
        if (w[0] == "weights") break;
        Step s{};
        const auto input = [&](size_t k) {
            const auto it = k < w.size() ? known.find(w[k]) : known.end();
            if (it == known.end()) throw std::runtime_error(kDamaged);
            s.inputs.push_back(it->second);
            return steps_[size_t(it->second)].channels;
        };
        const auto value = [&](size_t k, int low, int high) { return numberOf(k < w.size() ? w[k] : std::string_view(), low, high); };
        if (steps_.empty() != (w[0] == "input") || steps_.size() > 10000) throw std::runtime_error(kDamaged);
        size_t bias = 0, weights = 0;
        if (w[0] == "input") s.op = Op::Input, s.channels = value(2, 1, 64);
        else if (w[0] == "output") {
            input(2);
            result = s.inputs[0];
            continue;
        } else if (w[0] == "conv") {
            const int from = input(2);
            s.op = Op::Conv, s.channels = value(3, 1, 4096), s.size = value(4, 1, 15), s.gap = value(5, 1, 64);
            s.stride = value(6, 1, 2), s.alone = value(7, 0, 1) == 1, s.eight = value(8, 8, 16) == 8;
            if (s.size % 2 == 0 || (s.stride == 2 && (s.size < 3 || s.gap > 1)) || (s.alone && s.channels != from)) throw std::runtime_error(kDamaged);
            weights = size_t(s.alone ? 1 : from) * size_t(s.channels) * size_t(s.size * s.size), bias = size_t(s.channels);
        } else if (w[0] == "relu") s.op = Op::Relu, s.channels = input(2);
        else if (w[0] == "relu6") s.op = Op::Relu6, s.channels = input(2);
        else if (w[0] == "double") s.op = Op::Double, s.channels = input(2);
        else if (w[0] == "sigmoid") s.op = Op::Sigmoid, s.channels = input(2);
        else if (w[0] == "prelu") s.op = Op::Prelu, s.channels = input(2), bias = size_t(s.channels);
        else if (w[0] == "halve") s.op = Op::Halve, s.channels = input(2);
        else if (w[0] == "like") s.op = Op::Like, s.channels = input(2), input(3);
        else if (w[0] == "repeat") s.op = Op::Repeat, s.channels = input(2), s.size = value(3, 1, 16);
        else if (w[0] == "add") {
            s.op = Op::Add, s.channels = input(2);
            if (input(3) != s.channels) throw std::runtime_error(kDamaged);
        } else if (w[0] == "join") {
            s.op = Op::Join;
            for (size_t k = 2; k < w.size(); ++k) s.channels += input(k);
            if (s.channels > 100000) throw std::runtime_error(kDamaged);
        } else if (w[0] == "shuffle") {
            const int from = input(2);
            s.op = Op::Shuffle, s.size = value(3, 1, 16), s.channels = from / (s.size * s.size);
            if (s.channels * s.size * s.size != from || !s.channels) throw std::runtime_error(kDamaged);
        } else throw std::runtime_error(kDamaged);
        total += s.eight ? weights + size_t(s.channels) * 2 + bias * 2 : (weights + bias) * 2;
        if (total > file.size()) throw std::runtime_error(kDamaged);  // también evita reservar memoria de más
        s.weights.resize(weights);
        s.bias.resize(bias);
        known[std::string(w[1])] = int(steps_.size());
        for (int from : s.inputs) steps_[size_t(from)].lastUse = int(steps_.size());
        steps_.push_back(std::move(s));
    }
    if (result < 0 || size_t(result) + 1 != steps_.size() || file.size() != total) throw std::runtime_error(kDamaged);
    const auto half = [&] {
        Eigen::half h;
        std::memcpy(&h, file.data(), 2);
        file.remove_prefix(2);
        const auto v = float(h);
        if (!std::isfinite(v)) throw std::runtime_error(kDamaged);
        return v;
    };
    for (Step& s : steps_) {
        if (s.eight) {
            std::vector<float> scale(size_t(s.channels));
            for (float& v : scale) v = half();
            const size_t each = s.weights.size() / scale.size();
            for (size_t i = 0; i < s.weights.size(); ++i) s.weights[i] = float(static_cast<signed char>(file[i])) * scale[i / each];
            file.remove_prefix(s.weights.size());
        } else
            for (float& v : s.weights) v = half();
        for (float& v : s.bias) v = half();
    }
}

Tensor Net::run(Tensor input, std::stop_token stop) const {
    if (input.channels != inputChannels() || input.height < 1 || input.width < 1 || input.values.size() != input.area() * size_t(input.channels))
        throw std::runtime_error("La imagen no sirve para este modelo de IA");
    std::vector<Tensor> made(steps_.size());
    made[0] = std::move(input);
    for (size_t k = 1; k < steps_.size(); ++k) {
        if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el cálculo");
        const Step& s = steps_[k];
        const auto from = [&](size_t i) -> const Tensor& { return made[size_t(s.inputs[i])]; };
        // Lo que ya no se vuelve a usar se aprovecha sin copiarlo.
        const auto reused = [&] { return steps_[size_t(s.inputs[0])].lastUse == int(k) ? std::move(made[size_t(s.inputs[0])]) : made[size_t(s.inputs[0])]; };
        switch (s.op) {
            case Op::Input: break;
            case Op::Conv: made[k] = s.alone ? convolveAlone(from(0), s.size, s.gap, s.stride, s.weights, s.bias) : convolve(from(0), s.channels, s.size, s.gap, s.stride, s.weights, s.bias, stop); break;
            case Op::Relu: made[k] = each(reused(), [](float v, size_t) { return std::max(v, 0.f); }); break;
            case Op::Relu6: made[k] = each(reused(), [](float v, size_t) { return std::clamp(v, 0.f, 6.f); }); break;
            case Op::Double: made[k] = resized(from(0), from(0).height * 2, from(0).width * 2, false); break;
            case Op::Prelu: made[k] = each(reused(), [&](float v, size_t c) { return v < 0 ? v * s.bias[c] : v; }); break;
            case Op::Sigmoid: made[k] = each(reused(), [](float v, size_t) { return 1 / (1 + std::exp(-v)); }); break;
            case Op::Halve: made[k] = halve(from(0)); break;
            case Op::Like: made[k] = resized(from(0), from(1).height, from(1).width, true); break;
            case Op::Repeat: {
                const Tensor& in = from(0);
                Tensor out(in.channels, in.height * s.size, in.width * s.size);
                parallelFor(size_t(in.channels), 1, [&](size_t c) {
                    float* to = out.plane(int(c));
                    for (int y = 0; y < out.height; ++y)
                        for (int x = 0; x < out.width; ++x) *to++ = in.plane(int(c))[size_t(y / s.size) * size_t(in.width) + size_t(x / s.size)];
                });
                made[k] = std::move(out);
                break;
            }
            case Op::Add: {
                Tensor out = from(0);
                const Tensor& other = from(1);
                if (other.height != out.height || other.width != out.width) throw std::runtime_error(kDamaged);
                parallelFor(size_t(out.channels), 1, [&](size_t c) {
                    float* to = out.plane(int(c));
                    const float* add = other.plane(int(c));
                    for (size_t i = 0; i < out.area(); ++i) to[i] += add[i];
                });
                made[k] = std::move(out);
                break;
            }
            case Op::Join: {
                Tensor out(s.channels, from(0).height, from(0).width);
                float* to = out.values.data();
                for (size_t i = 0; i < s.inputs.size(); ++i) {
                    if (from(i).height != out.height || from(i).width != out.width) throw std::runtime_error(kDamaged);
                    to = std::copy(from(i).values.begin(), from(i).values.end(), to);
                }
                made[k] = std::move(out);
                break;
            }
            case Op::Shuffle: {
                const Tensor& in = from(0);
                Tensor out(s.channels, in.height * s.size, in.width * s.size);
                parallelFor(size_t(in.channels), 1, [&](size_t c) {
                    const int part = int(c) % (s.size * s.size), dy = part / s.size, dx = part % s.size;
                    const float* p = in.plane(int(c));
                    float* to = out.plane(int(c) / (s.size * s.size));
                    for (int y = 0; y < in.height; ++y)
                        for (int x = 0; x < in.width; ++x) to[size_t(y * s.size + dy) * size_t(out.width) + size_t(x * s.size + dx)] = *p++;
                });
                made[k] = std::move(out);
                break;
            }
        }
        for (int i : s.inputs)
            if (steps_[size_t(i)].lastUse == int(k)) made[size_t(i)] = {};
    }
    if (stop.stop_requested()) throw std::runtime_error("Se ha interrumpido el cálculo");
    return std::move(made.back());
}

std::shared_ptr<const Net> Net::shared(const std::string& name) {
    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const Net>> loaded;
    const std::lock_guard lock(mutex);
    if (const auto it = loaded.find(name); it != loaded.end()) return it->second;
    const auto here = programFolder();
    std::vector<std::filesystem::path> folders{here / "ia", here / "../share/fracture-fusion/ia", fromUtf8(FF_SOURCE_AI)};
#ifndef _WIN32
    if (const char* chosen = std::getenv("FF_IA")) folders.insert(folders.begin(), chosen);
#endif
    for (const auto& folder : folders) {
        std::error_code error;
        const auto file = folder / (name + ".ffia");
        if (std::filesystem::exists(file, error)) return loaded[name] = std::make_shared<const Net>(readFile(file));
    }
    throw std::runtime_error("Falta el modelo de IA «" + name + ".ffia». Tiene que estar en la carpeta «ia», junto al programa");
}

}  // namespace ff::ai
