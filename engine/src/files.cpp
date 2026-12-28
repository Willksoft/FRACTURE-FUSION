#include "ff/files.h"

#include <fstream>
#include <stdexcept>

namespace ff {

std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::string readFile(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::exists(path, error)) throw std::runtime_error("No existe el archivo «" + toUtf8(path) + "»");
    const std::string problem = "No se puede leer «" + toUtf8(path) + "»";
    if (!std::filesystem::is_regular_file(path, error)) throw std::runtime_error(problem);
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error(problem);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) throw std::runtime_error(problem);
    return text;
}

void writeFileSafely(const std::filesystem::path& path, std::string_view content) {
    const std::string problem = "No se puede escribir en «" + toUtf8(path) + "»";
    auto temporary = path;
    temporary += ".tmp";
    std::error_code error, ignored;
    {
        std::ofstream file(temporary, std::ios::binary);
        if (!file) throw std::runtime_error(problem);
        file.write(content.data(), std::streamsize(content.size()));
        file.close();
        if (!file) {
            std::filesystem::remove(temporary, ignored);
            throw std::runtime_error(problem);
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, ignored);
        throw std::runtime_error(problem);
    }
}

std::filesystem::path numberedFile(const std::filesystem::path& path, int frame) {
    std::string name = toUtf8(path.filename());
    const size_t first = name.find('#');
    const size_t end = first == std::string::npos ? first : name.find_first_not_of('#', first);
    const size_t width = first == std::string::npos ? 4 : std::min(end, name.size()) - first;
    std::string number = std::to_string(frame);
    if (number.size() < width) number.insert(0, width - number.size(), '0');
    if (first != std::string::npos) {
        name.replace(first, width, number);
        return path.parent_path() / fromUtf8(name);
    }
    return path.parent_path() / fromUtf8(toUtf8(path.stem()) + "_" + number + toUtf8(path.extension()));
}

}  // namespace ff
