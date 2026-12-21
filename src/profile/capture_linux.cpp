// Mesure sous Linux : un agent chargé par LD_PRELOAD écrit dans une table partagée, traduite ici en
// piles lisibles avec addr2line.
#include <fcntl.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <stdexcept>
#include <thread>

#include "profile/capture.hpp"
#include "profile/tables.hpp"
#include "util/files.hpp"
#include "util/process.hpp"

extern char** environ;

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kNsPerMs = 1e6;

/// Table partagée, dans un fichier temporaire creux supprimé en fin de portée.
class SharedTable {
public:
    explicit SharedTable(bool allocations) {
        std::string path = toUtf8(fs::temp_directory_path() / "dragon-eyes-XXXXXX");
        const int file = mkstemp(path.data());
        if (file < 0) throw std::runtime_error("création d'un fichier temporaire impossible");
        path_ = path;
        void* memory = MAP_FAILED;
        if (ftruncate(file, sizeof(agent::Table)) == 0) {
            memory =
                mmap(nullptr, sizeof(agent::Table), PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
        }
        close(file);
        if (memory == MAP_FAILED) {
            unlink(path_.c_str());
            throw std::runtime_error("mémoire partagée indisponible");
        }
        table_ = static_cast<agent::Table*>(memory);
        table_->ignoreAllocations = allocations ? 0 : 1;
    }
    ~SharedTable() {
        munmap(table_, sizeof(agent::Table));
        unlink(path_.c_str());
    }
    SharedTable(const SharedTable&) = delete;
    SharedTable& operator=(const SharedTable&) = delete;

    const agent::Table& get() const { return *table_; }
    const std::string& path() const { return path_; }

private:
    std::string path_;
    agent::Table* table_ = nullptr;
};

pid_t launch(const std::vector<std::string>& command, const std::string& tablePath) {
    const std::string agentPath = toUtf8(executableDirectory() / "libdragon_eyes_agent.so");
    if (!fs::exists(agentPath)) throw std::runtime_error("agent introuvable : " + agentPath);
    std::vector<std::string> variables;
    for (char** variable = environ; *variable != nullptr; ++variable) {
        variables.emplace_back(*variable);
    }
    variables.push_back("LD_PRELOAD=" + agentPath);
    variables.push_back(std::string(agent::kTableVariable) + "=" + tablePath);
    std::vector<std::string> storage = command;
    const auto pointers = [](std::vector<std::string>& texts) {
        std::vector<char*> result;
        result.reserve(texts.size() + 1);
        for (auto& text : texts) result.push_back(text.data());
        result.push_back(nullptr);
        return result;
    };
    pid_t pid = 0;
    const int error = posix_spawn(&pid, command.front().c_str(), nullptr, nullptr,
                                  pointers(storage).data(), pointers(variables).data());
    if (error != 0) throw std::runtime_error("lancement impossible : " + command.front());
    return pid;
}

struct Outcome {
    int exitCode = 0;
    int signal = 0;
    bool stopped = false;
    double cpuMs = 0.0;
    double durationMs = 0.0;
};

Outcome waitFor(pid_t pid, unsigned durationSeconds) {
    // Ctrl+C arrête le programme mesuré ; Dragon-Eyes doit survivre pour afficher le bilan.
    struct sigaction ignore {};
    struct sigaction previous {};
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGINT, &ignore, &previous);
    Outcome outcome;
    const auto start = Clock::now();
    int status = 0;
    rusage usage{};
    while (wait4(pid, &status, WNOHANG, &usage) == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const bool expired =
            durationSeconds > 0 && Clock::now() - start > std::chrono::seconds(durationSeconds);
        if (expired && !outcome.stopped) {
            outcome.stopped = true;
            kill(pid, SIGKILL);
        }
    }
    sigaction(SIGINT, &previous, nullptr);
    outcome.durationMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    outcome.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    const auto toMs = [](const timeval& time) {
        return static_cast<double>(time.tv_sec) * 1e3 + static_cast<double>(time.tv_usec) / 1e3;
    };
    outcome.cpuMs = toMs(usage.ru_utime) + toMs(usage.ru_stime);
    return outcome;
}

/// Regroupe les échantillons par pile et par fil. Le système peut en livrer moins que demandé :
/// chacun vaut une part égale du temps processeur total, lui mesuré exactement.
void addSamples(const agent::Table& table, const std::string& program, double cpuMs,
                Capture& capture) {
    const std::uint32_t count = std::min(table.samples.load(), agent::kSampleSlots);
    capture.samples = count;
    const auto toMs = [&](std::uint64_t time) {
        return time < table.startNs ? 0.0 : static_cast<double>(time - table.startNs) / kNsPerMs;
    };
    const std::uint32_t threads = std::min(table.threads.load(), agent::kThreadSlots);
    for (std::uint32_t i = 0; i < threads; ++i) {
        const auto& slot = table.threadSlots[i];
        RawThread thread;
        thread.id = slot.id;
        // Un fil hérite du nom du programme : seul un nom choisi nous renseigne.
        if (program != slot.name) thread.name = slot.name;
        thread.startMs = toMs(slot.startNs);
        thread.endMs = slot.endNs == 0 ? capture.durationMs : toMs(slot.endNs);
        thread.cpuMs = static_cast<double>(slot.cpuNs) / kNsPerMs;
        thread.waitMs = static_cast<double>(slot.waitNs) / kNsPerMs;
        if (slot.waitStack > 0) {  // Identifie un fil qui n'a fait qu'attendre.
            const auto& waiting = table.stacks[slot.waitStack - 1];
            RawStack stack;
            stack.frames.assign(waiting.frames, waiting.frames + waiting.depth.load());
            thread.stacks.insert(capture.stacks.size());
            capture.stacks.push_back(std::move(stack));
        }
        capture.threads.push_back(std::move(thread));
    }
    if (count == 0) return;
    const std::uint32_t own = table.ownSamples.load();
    const double weight = cpuMs / (static_cast<double>(count) + own);
    capture.ownMs = weight * own;
    std::map<std::uint32_t, std::size_t> stacks;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& sample = table.sampleSlots[i];
        if (sample.timeNs == 0) continue;
        const auto [known, inserted] = stacks.try_emplace(sample.stack, capture.stacks.size());
        if (inserted) {
            const auto& slot = table.stacks[sample.stack];
            RawStack stack;
            stack.frames.assign(slot.frames, slot.frames + slot.depth.load());
            capture.stacks.push_back(std::move(stack));
        }
        capture.stacks[known->second].cpuMs += weight;
        if (sample.thread >= capture.threads.size()) continue;
        RawThread& thread = capture.threads[sample.thread];
        thread.activity.emplace_back(toMs(sample.timeNs), weight);
        thread.stacks.insert(known->second);
    }
}

RawCrash describeCrash(const agent::CrashSlot& crash) {
    constexpr std::uint64_t kNullPage = 0x10000;
    RawCrash result;
    result.threadId = crash.thread;
    result.frames.assign(crash.frames, crash.frames + crash.depth.load());
    switch (crash.signal) {
        case SIGSEGV:
        case SIGBUS:
            result.kind = crash.address < kNullPage ? "pointeur nul déréférencé"
                                                    : "accès mémoire invalide ou pile débordée";
            break;
        case SIGFPE: result.kind = "division entière par zéro"; break;
        case SIGILL: result.kind = "instruction illégale"; break;
        case SIGABRT:
            result.kind = "arrêt d'urgence";
            result.detail = "abort(), assertion, exception non attrapée ou tas corrompu";
            break;
        default: result.kind = "signal " + std::to_string(crash.signal); break;
    }
    return result;
}

std::optional<fs::path> findAddr2line() {
    for (const char* name : {"addr2line", "llvm-addr2line", "llvm-addr2line-18"}) {
        if (auto program = findProgram(name)) return program;
    }
    return std::nullopt;
}

/// Sortie de `addr2line -a -f -C -i` : l'adresse, puis une paire fonction, fichier:ligne par
/// fonction, la plus profonde d'abord.
void parseAddr2line(const std::string& output, std::uint64_t base, const std::string& module,
                    Capture& capture) {
    std::vector<StackFrame>* frames = nullptr;
    std::string function;
    bool expectsFile = false;
    for (const auto raw : split(output, '\n')) {
        const std::string line = trim(raw);
        if (line.empty()) continue;
        if (!expectsFile && line.starts_with("0x")) {
            frames = &capture.symbols[base + std::stoull(line, nullptr, 16)];
            continue;
        }
        if (!expectsFile) {
            function = line == "??" ? "" : line;
            expectsFile = true;
            continue;
        }
        expectsFile = false;
        if (frames == nullptr) continue;
        StackFrame frame;
        frame.function = function;
        frame.module = module;
        const auto colon = line.rfind(':');
        const std::string file = line.substr(0, colon);
        if (!file.starts_with("??") && colon != std::string::npos) {
            frame.file = file;
            // « 42 (discriminator 3) » ou « ? ».
            frame.line = static_cast<unsigned>(std::strtoul(line.c_str() + colon + 1, nullptr, 10));
        }
        frames->push_back(std::move(frame));
    }
}

void resolveSymbols(const agent::Table& table, Capture& capture) {
    const auto tool = findAddr2line();
    if (!tool) {
        capture.notes.emplace_back("addr2line introuvable : installer binutils pour les noms");
    }
    std::map<std::uint32_t, std::vector<std::uint64_t>> byModule;
    const std::uint32_t modules = std::min(table.modules.load(), agent::kModuleSlots);
    for (const std::uint64_t address : capturedAddresses(capture)) {
        for (std::uint32_t i = 0; i < modules; ++i) {
            const auto& module = table.moduleSlots[i];
            if (address >= module.start && address < module.end) byModule[i].push_back(address);
        }
    }
    for (const auto& [index, addresses] : byModule) {
        const auto& module = table.moduleSlots[index];
        const std::string name = toUtf8(fs::path(module.path).filename());
        constexpr std::size_t kBatch = 1000;  // Longueur raisonnable de ligne de commande.
        for (std::size_t i = 0; tool && i < addresses.size(); i += kBatch) {
            std::vector<std::string> command{toUtf8(*tool), "-a", "-f",       "-C",
                                             "-i",          "-e", module.path};
            for (std::size_t j = i; j < std::min(i + kBatch, addresses.size()); ++j) {
                std::array<char, 32> text{};
                std::snprintf(text.data(), text.size(), "0x%llx",
                              static_cast<unsigned long long>(addresses[j] - module.base));
                command.emplace_back(text.data());
            }
            const auto result = runProcess(command);
            if (result) parseAddr2line(result->output, module.base, name, capture);
        }
        for (const std::uint64_t address : addresses) {
            auto& frames = capture.symbols[address];
            if (frames.empty()) frames.push_back({{}, {}, name, {}, 0});
        }
    }
}

/// Mémoire des variables thread_local : l'éditeur de liens la garde pour les fils suivants et la
/// gère seul. Ce n'est pas une fuite du programme.
void forgetLoaderBlocks(Capture& capture) {
    for (RawStack& stack : capture.stacks) {
        const auto caller = capture.symbols.find(stack.frames.front());
        if (caller == capture.symbols.end() || caller->second.empty()) continue;
        if (!caller->second.front().module.starts_with("ld-")) continue;
        stack.liveCount = 0;
        stack.liveBytes = 0;
    }
}

}  // namespace

Capture captureProgram(const CaptureOptions& options) {
    const SharedTable shared(options.allocations);
    const agent::Table& table = shared.get();
    const Outcome outcome =
        waitFor(launch(options.command, shared.path()), options.durationSeconds);
    if (table.ready.load() != agent::kReady) {
        throw std::runtime_error(
            "l'agent n'a pas pu être chargé (programme statique, 32 bits ou setuid ?)");
    }
    Capture capture;
    capture.exitCode = outcome.exitCode;
    capture.stopped = outcome.stopped;
    capture.durationMs = outcome.durationMs;
    constexpr std::size_t kKernelName = 15;
    const std::string name = toUtf8(fs::path(options.command.front()).filename());
    addSamples(table, name.substr(0, kKernelName), outcome.cpuMs, capture);
    addAllocations(table, capture);  // Et les attentes, notées dans la même table.
    if (table.crash.depth.load() > 0) capture.crashes.push_back(describeCrash(table.crash));
    resolveSymbols(table, capture);
    forgetLoaderBlocks(capture);
    return capture;
}

}  // namespace dragon_eyes
