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

}  // namespace ff
