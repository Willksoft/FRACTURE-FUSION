#include "ff/files.h"

#include <fstream>
#include <stdexcept>
#include <utility>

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

FileWriter::FileWriter(std::filesystem::path path) : path_(std::move(path)), temporary_(path_) {
    temporary_ += ".tmp";
    file_.open(temporary_, std::ios::binary);
    if (!file_) throw std::runtime_error("No se puede escribir en «" + toUtf8(path_) + "»");
}

FileWriter::~FileWriter() {
    if (temporary_.empty()) return;
    file_.close();
    std::error_code ignored;
    std::filesystem::remove(temporary_, ignored);
}

void FileWriter::check() {
    if (!file_) throw std::runtime_error("No se puede escribir en «" + toUtf8(path_) + "»");
}

void FileWriter::write(std::string_view content) {
    file_.write(content.data(), std::streamsize(content.size()));
    check();
    size_ += content.size();
}

void FileWriter::patch(uint64_t offset, std::string_view content) {
    file_.seekp(std::streamoff(offset));
    file_.write(content.data(), std::streamsize(content.size()));
    file_.seekp(0, std::ios::end);
    check();
}

const std::filesystem::path& FileWriter::flushed() {
    file_.flush();
    check();
    return temporary_;
}

void FileWriter::commit() {
    file_.close();
    check();
    std::error_code error;
    std::filesystem::rename(temporary_, path_, error);
    if (error) throw std::runtime_error("No se puede escribir en «" + toUtf8(path_) + "»");
    temporary_.clear();
}

void writeFileSafely(const std::filesystem::path& path, std::string_view content) {
    FileWriter file(path);
    file.write(content);
    file.commit();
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

std::string base64(std::string_view data) {
    static constexpr char kSigns[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(data.size() * 4 / 3 + 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        const uint32_t v = uint32_t(uint8_t(data[i])) << 16 | (i + 1 < data.size() ? uint32_t(uint8_t(data[i + 1])) << 8 : 0) | (i + 2 < data.size() ? uint32_t(uint8_t(data[i + 2])) : 0);
        out += kSigns[v >> 18], out += kSigns[v >> 12 & 63], out += i + 1 < data.size() ? kSigns[v >> 6 & 63] : '=', out += i + 2 < data.size() ? kSigns[v & 63] : '=';
    }
    return out;
}

}  // namespace ff
