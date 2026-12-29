#include "program_folder.h"

#include "ff/files.h"

#include <cstdlib>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace ff {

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

std::filesystem::path findDataFolder(const std::string& name, const std::string& file) {
    const auto here = programFolder();
    std::vector<std::filesystem::path> folders{here / name, here / "../share/fracture-fusion" / name, fromUtf8(FF_SOURCE_DATA) / name};
#ifndef _WIN32
    std::string variable = "FF_" + name;
    for (char& c : variable)
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (const char* chosen = std::getenv(variable.c_str())) folders.insert(folders.begin(), chosen);
#endif
    for (const auto& folder : folders) {
        std::error_code error;
        if (std::filesystem::exists(folder / file, error)) return folder;
    }
    return {};
}

}  // namespace ff
