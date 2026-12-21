#include "util/process.hpp"

#include <array>
#include <cstdlib>
#include <mutex>
#include <sstream>

#include "util/files.hpp"

#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <iostream>
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace dragon_eyes {

#ifdef _WIN32

std::wstring quoteArgument(const std::wstring& argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        quoted.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        quoted += c;
    }
    quoted.append(backslashes * 2, L'\\');
    return quoted + L"\"";
}

namespace {

std::wstring commandLine(const std::vector<std::string>& command) {
    std::wstring line;
    for (const auto& argument : command) {
        if (!line.empty()) line += L' ';
        const std::u8string utf8(argument.begin(), argument.end());
        line += quoteArgument(fs::path(utf8).wstring());
    }
    return line;
}

}  // namespace

std::optional<ProcessResult> runProcess(const std::vector<std::string>& command,
                                        bool captureStderr) {
    std::wstring line = commandLine(command);

    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE readEnd = nullptr;
    HANDLE writeEnd = nullptr;
    PROCESS_INFORMATION process{};
    {
        // Les handles héritables fuiraient dans un autre CreateProcess concurrent, ce qui
        // bloquerait la lecture du tube jusqu'à la fin de ce second processus.
        static std::mutex spawnMutex;
        const std::lock_guard lock(spawnMutex);
        if (!CreatePipe(&readEnd, &writeEnd, &inheritable, 0)) return std::nullopt;
        SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul =
            CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        &inheritable, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = nul;
        startup.hStdOutput = writeEnd;
        startup.hStdError = captureStderr ? writeEnd : nul;
        const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
        CloseHandle(writeEnd);
        CloseHandle(nul);
        if (!created) {
            CloseHandle(readEnd);
            return std::nullopt;
        }
    }

    ProcessResult result;
    std::array<char, 65536> buffer{};
    DWORD count = 0;
    while (ReadFile(readEnd, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) &&
           count > 0) {
        result.output.append(buffer.data(), count);
    }
    CloseHandle(readEnd);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    result.exitCode = static_cast<int>(exitCode);
    return result;
}

std::optional<AttachedResult> runAttached(const std::vector<std::string>& command,
                                          unsigned durationSeconds) {
    std::wstring line = commandLine(command);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // Une DLL manquante doit donner un code d'erreur, pas une boîte de dialogue.
    const UINT previousMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                        nullptr, &startup, &process);
    SetErrorMode(previousMode);
    if (!created) return std::nullopt;

    AttachedResult result;
    constexpr DWORD kMilliseconds = 1000;
    const DWORD delay = durationSeconds > 0 ? durationSeconds * kMilliseconds : INFINITE;
    if (WaitForSingleObject(process.hProcess, delay) == WAIT_TIMEOUT) {
        result.stopped = true;
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    result.exitCode = static_cast<int>(exitCode);
    return result;
}

void setEnvironmentVariable(const std::string& name, const std::optional<std::string>& value) {
    // Vide, elle est supprimée. Cette fonction met aussi à jour ce que reçoivent nos enfants.
    _putenv_s(name.c_str(), value.value_or("").c_str());
}

bool openInBrowser(const fs::path& file) {
    const auto status = reinterpret_cast<INT_PTR>(  // dragon-eyes-ignore: idiome documenté
        ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return status > 32;
}

#else

namespace {

struct Spawned {
    pid_t pid = 0;
    int output = -1;  ///< Extrémité à lire du tube, à fermer par l'appelant.
};

/// Lance un programme relié à un tube. `redirect` y branche les sorties voulues.
template <typename Redirect>
std::optional<Spawned> spawnWithPipe(const std::vector<std::string>& command,
                                     const Redirect& redirect) {
    std::vector<std::string> storage = command;
    std::vector<char*> arguments;
    arguments.reserve(storage.size() + 1);
    for (auto& argument : storage) arguments.push_back(argument.data());
    arguments.push_back(nullptr);

    std::array<int, 2> ends{};
    if (pipe(ends.data()) != 0) return std::nullopt;
    for (const int end : ends) fcntl(end, F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    redirect(actions, ends[1]);
    Spawned spawned{0, ends[0]};
    const int error =
        posix_spawnp(&spawned.pid, arguments[0], &actions, nullptr, arguments.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (error == 0) return spawned;
    close(ends[0]);
    return std::nullopt;
}

/// Montre et conserve ce que le programme écrit dans stderr.
class ErrorRelay {
public:
    explicit ErrorRelay(int end) : end_(end) { fcntl(end_, F_SETFL, O_NONBLOCK); }
    ~ErrorRelay() { close(end_); }
    ErrorRelay(const ErrorRelay&) = delete;
    ErrorRelay& operator=(const ErrorRelay&) = delete;

    /// Attend un court instant s'il n'y a rien à lire.
    void wait() {
        constexpr int kPause = 20;
        pollfd watched{open_ ? end_ : -1, POLLIN, 0};  // -1 : simple attente.
        poll(&watched, 1, kPause);
        read();
    }

    void read() {
        constexpr std::size_t kMaximum = std::size_t{16} << 20U;
        std::array<char, 65536> buffer{};
        while (open_) {
            const ssize_t count = ::read(end_, buffer.data(), buffer.size());
            open_ = count != 0;
            if (count <= 0) return;
            const std::string_view text(buffer.data(), static_cast<std::size_t>(count));
            std::cerr << text << std::flush;
            if (text_.size() < kMaximum) text_ += text;
        }
    }

    const std::string& text() const { return text_; }

private:
    int end_;
    bool open_ = true;
    std::string text_;
};

}  // namespace

std::optional<AttachedResult> runAttached(const std::vector<std::string>& command,
                                          unsigned durationSeconds) {
    const auto spawned =
        spawnWithPipe(command, [](posix_spawn_file_actions_t& actions, int writeEnd) {
            posix_spawn_file_actions_adddup2(&actions, writeEnd, STDERR_FILENO);
        });
    if (!spawned) return std::nullopt;
    ErrorRelay relay(spawned->output);

    using Clock = std::chrono::steady_clock;
    AttachedResult result;
    auto deadline = durationSeconds > 0 ? Clock::now() + std::chrono::seconds(durationSeconds)
                                        : Clock::time_point::max();
    int status = 0;
    while (waitpid(spawned->pid, &status, WNOHANG) == 0) {
        relay.wait();
        if (Clock::now() < deadline) continue;
        // Un programme qui ignore la demande est arrêté de force.
        kill(spawned->pid, result.stopped ? SIGKILL : SIGTERM);
        result.stopped = true;
        deadline += std::chrono::seconds(1);
    }
    relay.read();
    result.errors = relay.text();
    constexpr int kSignalBase = 128;  // Convention des shells.
    result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : kSignalBase + WTERMSIG(status);
    return result;
}

void setEnvironmentVariable(const std::string& name, const std::optional<std::string>& value) {
    if (value) {
        setenv(name.c_str(), value->c_str(), 1);
    } else {
        unsetenv(name.c_str());
    }
}

std::optional<ProcessResult> runProcess(const std::vector<std::string>& command,
                                        bool captureStderr) {
    const auto spawned =
        spawnWithPipe(command, [&](posix_spawn_file_actions_t& actions, int writeEnd) {
            posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
            posix_spawn_file_actions_adddup2(&actions, writeEnd, STDOUT_FILENO);
            if (captureStderr) {
                posix_spawn_file_actions_adddup2(&actions, writeEnd, STDERR_FILENO);
            } else {
                posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
            }
        });
    if (!spawned) return std::nullopt;

    ProcessResult result;
    std::array<char, 65536> buffer{};
    for (ssize_t count = 0; (count = read(spawned->output, buffer.data(), buffer.size())) > 0;) {
        result.output.append(buffer.data(), static_cast<std::size_t>(count));
    }
    close(spawned->output);
    int status = 0;
    waitpid(spawned->pid, &status, 0);
    result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return result;
}

bool openInBrowser(const fs::path& file) {
    const auto result = runProcess({"xdg-open", toUtf8(file)});
    return result && result->exitCode == 0;
}

#endif

std::optional<std::string> environmentVariable(const std::string& name) {
#ifdef _WIN32
    char* raw = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&raw, &length, name.c_str()) != 0 || raw == nullptr) return std::nullopt;
    const std::string value(raw);
    std::free(raw);
#else
    const char* raw = std::getenv(name.c_str());
    const std::string value(raw != nullptr ? raw : "");
#endif
    return value.empty() ? std::nullopt : std::optional(value);
}

std::optional<fs::path> findProgram(const std::string& name) {
#ifdef _WIN32
    constexpr char separator = ';';
    const std::string fileName = name + ".exe";
#else
    constexpr char separator = ':';
    const std::string& fileName = name;
#endif
    std::istringstream directories(environmentVariable("PATH").value_or(""));
    for (std::string directory; std::getline(directories, directory, separator);) {
        const fs::path folder(directory);
        if (!folder.is_absolute()) continue;
        std::error_code error;
        if (fs::is_regular_file(folder / fileName, error)) return folder / fileName;
    }
    return std::nullopt;
}

}  // namespace dragon_eyes
