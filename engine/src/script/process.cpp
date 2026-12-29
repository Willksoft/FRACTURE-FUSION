#include "script/process.h"

#include "ff/files.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace ff::script {

std::vector<std::filesystem::path> findPrograms(const std::string& name) {
    std::vector<std::filesystem::path> found;
#ifdef _WIN32
    const wchar_t* list = _wgetenv(L"PATH");
    const std::wstring all = list ? list : L"";
    const wchar_t separator = L';';
    const std::string file = name + ".exe";
#else
    const char* list = std::getenv("PATH");
    const std::string all = list ? list : "";
    const char separator = ':';
    const std::string& file = name;
#endif
    for (size_t start = 0; start <= all.size();) {
        const size_t end = std::min(all.find(separator, start), all.size());
        const std::filesystem::path folder(all.substr(start, end - start));
        std::error_code ignored;
        if (folder.is_absolute() && std::filesystem::is_regular_file(folder / file, ignored)) found.push_back(folder / file);
        start = end + 1;
    }
    return found;
}

#ifdef _WIN32

struct Process::Impl {
    HANDLE process = nullptr, in = nullptr, out = nullptr;
};

std::unique_ptr<Process> Process::start(const std::filesystem::path& program, const std::vector<std::string>& arguments) {
    // Los argumentos son del propio programa y no llevan comillas ni acaban en barra.
    std::wstring line = L"\"" + program.wstring() + L"\"";
    for (const auto& a : arguments) line += L" \"" + fromUtf8(a).wstring() + L"\"";
    HANDLE childIn = nullptr, childOut = nullptr, in = nullptr, out = nullptr;
    if (!CreatePipe(&childIn, &in, nullptr, 1 << 16)) return nullptr;
    if (!CreatePipe(&out, &childOut, nullptr, 1 << 16)) {
        CloseHandle(childIn);
        CloseHandle(in);
        return nullptr;
    }
    SetHandleInformation(childIn, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SetHandleInformation(childOut, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SetEnvironmentVariableW(L"PYTHONHASHSEED", L"0");

    // Solo hereda sus dos extremos, aunque otro hilo esté lanzando otro programa.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> storage(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    HANDLE inherited[] = {childIn, childOut};
    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof info;
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = childIn;
    info.StartupInfo.hStdOutput = childOut;
    info.lpAttributeList = attributes;
    PROCESS_INFORMATION started{};
    bool ok = InitializeProcThreadAttributeList(attributes, 1, 0, &size);
    if (ok) {
        ok = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr, nullptr) &&
             CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &info.StartupInfo, &started);
        DeleteProcThreadAttributeList(attributes);
    }
    CloseHandle(childIn);
    CloseHandle(childOut);
    if (!ok) {
        CloseHandle(in);
        CloseHandle(out);
        return nullptr;
    }
    CloseHandle(started.hThread);
    std::unique_ptr<Process> p(new Process);
    p->impl_->process = started.hProcess;
    p->impl_->in = in;
    p->impl_->out = out;
    return p;
}

Process::~Process() {
    kill();
    closeInput();
    CloseHandle(impl_->out);
    CloseHandle(impl_->process);
}

void Process::kill() { TerminateProcess(impl_->process, UINT(-1)); }

void Process::closeInput() {
    if (impl_->in) CloseHandle(impl_->in);
    impl_->in = nullptr;
}

int Process::wait() {
    DWORD code = DWORD(-1);
    WaitForSingleObject(impl_->process, INFINITE);
    return GetExitCodeProcess(impl_->process, &code) ? int(code) : -1;
}

size_t Process::readSome(void* data, size_t size) {
    DWORD done = 0;
    return ReadFile(impl_->out, data, DWORD(std::min(size, size_t(1) << 20)), &done, nullptr) ? size_t(done) : 0;
}

bool Process::write(const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size > 0) {
        DWORD done = 0;
        if (!WriteFile(impl_->in, p, DWORD(std::min(size, size_t(1) << 20)), &done, nullptr)) return false;
        p += done;
        size -= done;
    }
    return true;
}

bool Process::read(void* data, size_t size) {
    char* p = static_cast<char*>(data);
    while (size > 0) {
        DWORD done = 0;
        if (!ReadFile(impl_->out, p, DWORD(std::min(size, size_t(1) << 20)), &done, nullptr) || done == 0) return false;
        p += done;
        size -= done;
    }
    return true;
}

#else

struct Process::Impl {
    pid_t pid = -1;
    int channel = -1;
    // Una vez recogido, su número puede ser ya de otro programa.
    std::mutex one;
    bool gone = false;
};

std::unique_ptr<Process> Process::start(const std::filesystem::path& program, const std::vector<std::string>& arguments) {
    // Un par de enchufes en lugar de tuberías: escribir a un programa que ha
    // terminado da un error y no una señal que cerraría este.
    int ends[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0) return nullptr;
    for (const int end : ends) fcntl(end, F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 0);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    std::string name = program.string(), seed = "PYTHONHASHSEED=0";
    std::vector<std::string> copies = arguments;
    std::vector<char*> argv{name.data()}, environment{seed.data()};
    for (auto& a : copies) argv.push_back(a.data());
    argv.push_back(nullptr);
    for (char** e = environ; *e; ++e)
        if (!std::string_view(*e).starts_with("PYTHONHASHSEED=")) environment.push_back(*e);
    environment.push_back(nullptr);
    pid_t pid = -1;
    const int error = posix_spawn(&pid, name.c_str(), &actions, nullptr, argv.data(), environment.data());
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (error != 0) {
        close(ends[0]);
        return nullptr;
    }
    std::unique_ptr<Process> p(new Process);
    p->impl_->pid = pid;
    p->impl_->channel = ends[0];
    return p;
}

Process::~Process() {
    kill();
    wait();
    close(impl_->channel);
}

int Process::wait() {
    // Primero se espera sin recogerlo, para que otro hilo pueda terminarlo entretanto.
    if (siginfo_t info; !impl_->gone)
        while (waitid(P_PID, id_t(impl_->pid), &info, WEXITED | WNOWAIT) < 0 && errno == EINTR) {}
    const std::lock_guard lock(impl_->one);
    int status = 0;
    if (impl_->gone) return -1;
    while (waitpid(impl_->pid, &status, 0) < 0 && errno == EINTR) {}
    impl_->gone = true;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void Process::closeInput() { shutdown(impl_->channel, SHUT_WR); }

size_t Process::readSome(void* data, size_t size) {
    for (;;) {
        const ssize_t done = recv(impl_->channel, data, size, 0);
        if (done < 0 && errno == EINTR) continue;
        return done > 0 ? size_t(done) : 0;
    }
}

void Process::kill() {
    if (const std::lock_guard lock(impl_->one); !impl_->gone) ::kill(impl_->pid, SIGKILL);
    // Si el código ha lanzado otros programas, tampoco se espera por ellos.
    shutdown(impl_->channel, SHUT_RDWR);
}

bool Process::write(const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size > 0) {
        const ssize_t done = send(impl_->channel, p, size, MSG_NOSIGNAL);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return false;
        p += done;
        size -= size_t(done);
    }
    return true;
}

bool Process::read(void* data, size_t size) {
    char* p = static_cast<char*>(data);
    while (size > 0) {
        const ssize_t done = recv(impl_->channel, p, size, 0);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return false;
        p += done;
        size -= size_t(done);
    }
    return true;
}

#endif

Process::Process() : impl_(std::make_unique<Impl>()) {}

}  // namespace ff::script
