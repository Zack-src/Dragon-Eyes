// Mesure sous Windows : Dragon-Eyes se comporte en débogueur du programme.
//
// L'API de débogage signale modules, fils et plantages. Entre deux évènements, chaque fil actif est
// suspendu un instant pour relever sa pile. Les allocations sont notées par un agent, chargé dans
// le programme avant son point d'entrée.
#include <windows.h>

#include <dbghelp.h>
#include <intrin.h>
#include <timeapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>

#include "profile/agent/table.hpp"
#include "profile/capture.hpp"
#include "profile/tables.hpp"
#include "util/files.hpp"
#include "util/process.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

using Clock = std::chrono::steady_clock;

double milliseconds(Clock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

/// Handle fermé en fin de portée.
struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

/// Table partagée avec l'agent, visible du programme sous un nom unique.
class SharedTable {
public:
    SharedTable() {
        name_ = "Local\\dragon-eyes-" + std::to_string(GetCurrentProcessId()) + "-" +
                std::to_string(GetTickCount64());
        mapping_.reset(CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          sizeof(agent::Table), name_.c_str()));
        if (!mapping_) return;
        table_ = static_cast<agent::Table*>(
            MapViewOfFile(mapping_.get(), FILE_MAP_ALL_ACCESS, 0, 0, sizeof(agent::Table)));
    }
    ~SharedTable() {
        if (table_ != nullptr) UnmapViewOfFile(table_);
    }
    SharedTable(const SharedTable&) = delete;
    SharedTable& operator=(const SharedTable&) = delete;

    const agent::Table* get() const { return table_; }
    const std::string& name() const { return name_; }

private:
    std::string name_;
    UniqueHandle mapping_;
    agent::Table* table_ = nullptr;
};

struct CrashKind {
    const char* kind;
    const char* detail;
};

CrashKind describe(const EXCEPTION_RECORD& record) {
    constexpr ULONG_PTR kNullPage = 0x10000;
    switch (record.ExceptionCode) {
        case EXCEPTION_ACCESS_VIOLATION:
            if (record.NumberParameters > 1 && record.ExceptionInformation[1] < kNullPage) {
                return {"pointeur nul déréférencé",
                        record.ExceptionInformation[0] == 1 ? "écriture" : "lecture"};
            }
            return {"accès mémoire invalide",
                    record.ExceptionInformation[0] == 1 ? "écriture" : "lecture ou exécution"};
        case EXCEPTION_STACK_OVERFLOW: return {"débordement de pile", "récursion sans fin ?"};
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return {"division entière par zéro", ""};
        case EXCEPTION_ILLEGAL_INSTRUCTION: return {"instruction illégale", ""};
        case EXCEPTION_BREAKPOINT: return {"point d'arrêt", "assertion ou __debugbreak()"};
        case 0xC0000374: return {"tas corrompu", "double libération ou écriture hors bornes"};
        case 0xC0000409: return {"arrêt d'urgence", "abort(), std::terminate() ou pile corrompue"};
        case 0xE06D7363: return {"exception C++ non attrapée", ""};
        default: return {"exception système", ""};
    }
}

/// Session DbgHelp, fermée en fin de portée.
class SymbolSession {
public:
    SymbolSession(HANDLE session, const fs::path& folder) : handle_(session) {
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME |
                      SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
        // Chemin explicite : celui de l'environnement pourrait télécharger des symboles.
        SymInitializeW(session, folder.c_str(), FALSE);
    }
    ~SymbolSession() { SymCleanup(handle_); }
    SymbolSession(const SymbolSession&) = delete;
    SymbolSession& operator=(const SymbolSession&) = delete;

    HANDLE get() const { return handle_; }

private:
    HANDLE handle_;
};

/// Piles du programme en cours, et noms et lignes lus dans les fichiers .pdb.
class Symbolizer {
public:
    /// Les noms sont lus dans une session à part, dont le handle n'est qu'un numéro : liée au
    /// programme, DbgHelp relirait sa mémoire et échouerait au hasard une fois celui-ci terminé.
    Symbolizer(HANDLE process, const fs::path& program)
        : walker_(process, program.parent_path()), names_(this, program.parent_path()) {}

    /// `size` est indispensable : DbgHelp lit les symboles plus tard, et sans elle ne sait pas
    /// quelles adresses appartiennent au module.
    void addModule(HANDLE file, const void* base, DWORD size) {
        std::wstring path(32768, L'\0');
        path.resize(GetFinalPathNameByHandleW(file, path.data(), static_cast<DWORD>(path.size()),
                                              FILE_NAME_NORMALIZED));
        if (path.starts_with(L"\\\\?\\")) path.erase(0, 4);
        for (const SymbolSession* session : {&walker_, &names_}) {
            SymLoadModuleExW(session->get(), nullptr, path.c_str(), nullptr, agent::addressOf(base),
                             size, nullptr, 0);
        }
    }

    std::vector<std::uint64_t> walk(HANDLE thread, CONTEXT context) const {
        constexpr std::size_t kMaxFrames = 128;
        STACKFRAME64 frame{};
        frame.AddrPC = {context.Rip, 0, AddrModeFlat};
        frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
        frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
        std::vector<std::uint64_t> addresses;
        while (addresses.size() < kMaxFrames &&
               StackWalk64(IMAGE_FILE_MACHINE_AMD64, walker_.get(), thread, &frame, &context,
                           nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) &&
               frame.AddrPC.Offset != 0) {
            // Sauf pour la première, c'est une adresse de retour : on recule dans l'appel.
            addresses.push_back(frame.AddrPC.Offset - (addresses.empty() ? 0 : 1));
        }
        return addresses;
    }

    std::vector<StackFrame> resolve(std::uint64_t address) const {
        std::vector<StackFrame> frames;
        const std::string module = moduleName(address);
        const DWORD inlined = SymAddrIncludeInlineTrace(names_.get(), address);
        DWORD context = 0;
        DWORD index = 0;
        const bool known = inlined > 0 && SymQueryInlineTrace(names_.get(), address, 0, address,
                                                              address, &context, &index);
        for (DWORD i = 0; known && i < inlined; ++i) {
            frames.push_back(frameAt(address, context + i, module));
        }
        frames.push_back(
            frameAt(address, known ? context + inlined : INLINE_FRAME_CONTEXT_IGNORE, module));
        return frames;
    }

private:
    std::string moduleName(std::uint64_t address) const {
        IMAGEHLP_MODULEW64 module{};
        module.SizeOfStruct = sizeof(module);
        if (!SymGetModuleInfoW64(names_.get(), address, &module)) return {};
        return toUtf8(fs::path(module.ImageName).filename());
    }

    StackFrame frameAt(std::uint64_t address, DWORD context, const std::string& module) const {
        StackFrame result;
        result.module = module;
        constexpr std::size_t kMaxName = 1024;
        alignas(SYMBOL_INFOW)
            std::array<std::byte, sizeof(SYMBOL_INFOW) + kMaxName * sizeof(wchar_t)>
                storage{};
        // dragon-eyes-ignore: DbgHelp écrit le nom à la suite de la structure.
        auto* symbol = reinterpret_cast<SYMBOL_INFOW*>(storage.data());
        symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
        symbol->MaxNameLen = kMaxName;
        DWORD64 offset = 0;
        if (SymFromInlineContextW(names_.get(), address, context, &offset, symbol)) {
            result.function = toUtf8(fs::path(symbol->Name));
        }
        IMAGEHLP_LINEW64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD displacement = 0;
        if (SymGetLineFromInlineContextW(names_.get(), address, context, 0, &displacement, &line)) {
            result.file = toUtf8(fs::path(line.FileName));
            result.line = line.LineNumber;
        }
        return result;
    }

    SymbolSession walker_;
    SymbolSession names_;
};

struct Thread {
    HANDLE handle = nullptr;  ///< Appartient au système de débogage.
    std::size_t index = 0;    ///< Dans Capture::threads.
    ULONG64 cycles = 0;
    std::optional<std::size_t> stack;
    double observedMs = 0.0;  ///< Durée de la dernière observation.
};

class Debugger {
public:
    explicit Debugger(const CaptureOptions& options) : options_(options) {}

    Capture run() {
        launch();
        timeBeginPeriod(1);
        SetConsoleCtrlHandler(ignoreInterrupt, TRUE);
        while (!finished_) step();
        SetConsoleCtrlHandler(ignoreInterrupt, FALSE);
        timeEndPeriod(1);
        capture_.durationMs = elapsed();
        if (options_.allocations) collectAllocations();
        for (const std::uint64_t address : capturedAddresses(capture_)) {
            capture_.symbols.emplace(address, symbols_->resolve(address));
        }
        return std::move(capture_);
    }

private:
    /// Ctrl+C arrête le programme mesuré ; Dragon-Eyes doit survivre pour afficher le bilan.
    static BOOL WINAPI ignoreInterrupt(DWORD) { return TRUE; }

    double elapsed() const { return milliseconds(Clock::now() - start_); }

    void launch() {
        const fs::path program = fromUtf8(options_.command.front());
        std::wstring line;
        for (const auto& argument : options_.command) {
            if (!line.empty()) line += L' ';
            line += quoteArgument(fromUtf8(argument).wstring());
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = inheritable(STD_INPUT_HANDLE);
        startup.hStdOutput = inheritable(STD_OUTPUT_HANDLE);
        startup.hStdError = inheritable(STD_ERROR_HANDLE);
        SetEnvironmentVariableA(agent::kTableVariable, table_.name().c_str());
        // Sous débogueur, Windows active un tas lent rempli de vérifications.
        SetEnvironmentVariableA("_NO_DEBUG_HEAP", "1");
        PROCESS_INFORMATION process{};
        const BOOL created =
            CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                           DEBUG_ONLY_THIS_PROCESS, nullptr, nullptr, &startup, &process);
        SetEnvironmentVariableA(agent::kTableVariable, nullptr);
        SetEnvironmentVariableA("_NO_DEBUG_HEAP", nullptr);
        if (!created) {
            throw std::runtime_error("lancement impossible : " + options_.command.front());
        }
        CloseHandle(process.hThread);
        process_.reset(process.hProcess);
        BOOL is32Bit = FALSE;
        if (IsWow64Process(process_.get(), &is32Bit) && is32Bit) {
            TerminateProcess(process_.get(), 1);
            throw std::runtime_error("profile ne prend en charge que les programmes 64 bits");
        }
        symbols_.emplace(process_.get(), program);
        restartClock();
    }

    static HANDLE inheritable(DWORD stream) {
        const HANDLE handle = GetStdHandle(stream);
        SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        return handle;
    }

    void restartClock() {
        start_ = lastSample_ = Clock::now();
        startTicks_ = __rdtsc();
    }

    void step() {
        DEBUG_EVENT event{};
        constexpr DWORD kIntervalMs = 1;
        if (WaitForDebugEvent(&event, kIntervalMs)) {
            const DWORD status = handle(event);
            ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status);
        }
        if (finished_ || !running_) return;
        if (Clock::now() - lastSample_ >= std::chrono::milliseconds(kIntervalMs)) sample();
        const double limit = options_.durationSeconds * 1000.0;
        if (limit > 0 && elapsed() > limit && !capture_.stopped) {
            capture_.stopped = true;
            TerminateProcess(process_.get(), 1);
        }
    }

    DWORD handle(const DEBUG_EVENT& event) {
        switch (event.dwDebugEventCode) {
            case CREATE_PROCESS_DEBUG_EVENT: {
                const auto& info = event.u.CreateProcessInfo;
                addModule(info.hFile, info.lpBaseOfImage);
                if (info.hFile != nullptr) CloseHandle(info.hFile);
                addThread(event.dwThreadId, info.hThread);
                const auto base = agent::addressOf(info.lpBaseOfImage);
                entryPoint_ = base + imageHeader(base).AddressOfEntryPoint;
                placeBreakpoint();
                break;
            }
            case LOAD_DLL_DEBUG_EVENT:
                addModule(event.u.LoadDll.hFile, event.u.LoadDll.lpBaseOfDll);
                if (event.u.LoadDll.hFile != nullptr) CloseHandle(event.u.LoadDll.hFile);
                break;
            case CREATE_THREAD_DEBUG_EVENT:
                addThread(event.dwThreadId, event.u.CreateThread.hThread);
                break;
            case EXIT_THREAD_DEBUG_EVENT: closeThread(event.dwThreadId); break;
            case EXIT_PROCESS_DEBUG_EVENT:
                while (!threads_.empty()) closeThread(threads_.begin()->first);
                capture_.exitCode = static_cast<int>(event.u.ExitProcess.dwExitCode);
                finished_ = true;
                break;
            case EXCEPTION_DEBUG_EVENT: return exception(event);
            default: break;
        }
        return DBG_CONTINUE;
    }

    // --- Point d'entrée et chargement de l'agent ------------------------------------

    template <typename Value>
    Value read(std::uint64_t address) const {
        Value value{};
        // dragon-eyes-ignore: adresse dans un autre processus, jamais déréférencée ici.
        ReadProcessMemory(process_.get(), reinterpret_cast<const void*>(address), &value,
                          sizeof(value), nullptr);
        return value;
    }

    void write(std::uint64_t address, const void* data, std::size_t size) const {
        // dragon-eyes-ignore: adresse dans un autre processus, jamais déréférencée ici.
        void* target = reinterpret_cast<void*>(address);
        WriteProcessMemory(process_.get(), target, data, size, nullptr);
        FlushInstructionCache(process_.get(), target, size);
    }

    IMAGE_OPTIONAL_HEADER64 imageHeader(std::uint64_t base) const {
        const auto dos = read<IMAGE_DOS_HEADER>(base);
        return read<IMAGE_NT_HEADERS64>(base + static_cast<DWORD>(dos.e_lfanew)).OptionalHeader;
    }

    void addModule(HANDLE file, const void* base) {
        symbols_->addModule(file, base, imageHeader(agent::addressOf(base)).SizeOfImage);
    }

    void placeBreakpoint() {
        constexpr std::uint8_t kInterrupt = 0xCC;
        entryByte_ = read<std::uint8_t>(entryPoint_);
        write(entryPoint_, &kInterrupt, 1);
    }

    /// Au point d'entrée, tout est chargé mais rien du programme n'a encore tourné. On y fait
    /// appeler LoadLibraryW(agent), dont le retour retombe sur ce même point d'arrêt.
    void atEntryPoint(HANDLE thread) {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        GetThreadContext(thread, &context);
        if (!loadingAgent_) {
            context.Rip = entryPoint_;
            entryContext_ = context;
            if (options_.allocations && callLoadLibrary(thread, context)) {
                loadingAgent_ = true;
                return;
            }
        }
        write(entryPoint_, &entryByte_, 1);
        SetThreadContext(thread, &entryContext_);
        running_ = true;
        restartClock();
    }

    bool callLoadLibrary(HANDLE thread, CONTEXT context) const {
        const fs::path library = executableDirectory() / "dragon_eyes_agent.dll";
        std::error_code error;
        if (table_.get() == nullptr || !fs::exists(library, error)) return false;
        const std::wstring path = library.wstring();
        const std::size_t size = (path.size() + 1) * sizeof(wchar_t);
        void* remote =
            VirtualAllocEx(process_.get(), nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (remote == nullptr) return false;
        write(agent::addressOf(remote), path.c_str(), size);
        // kernel32 est à la même adresse dans tous les processus d'une session.
        const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        context.Rcx = agent::addressOf(remote);
        context.Rip = agent::addressOf(reinterpret_cast<const void*>(  // dragon-eyes-ignore: idem.
            GetProcAddress(kernel, "LoadLibraryW")));
        constexpr std::uint64_t kAlignment = 16;
        constexpr std::uint64_t kMargin = 256;
        context.Rsp = (context.Rsp - kMargin) / kAlignment * kAlignment - sizeof(std::uint64_t);
        write(context.Rsp, &entryPoint_, sizeof(entryPoint_));
        return SetThreadContext(thread, &context) != 0;
    }

    DWORD exception(const DEBUG_EVENT& event) {
        const auto& [record, firstChance] = event.u.Exception;
        const std::uint64_t address = agent::addressOf(record.ExceptionAddress);
        if (record.ExceptionCode == EXCEPTION_BREAKPOINT && !running_) {
            // Le premier arrêt vient du chargeur de Windows, le suivant est le nôtre.
            if (address == entryPoint_) atEntryPoint(threads_.at(event.dwThreadId).handle);
            return DBG_CONTINUE;
        }
        if (firstChance == 0) recordCrash(event.dwThreadId, record);
        return DBG_EXCEPTION_NOT_HANDLED;
    }

    void recordCrash(DWORD threadId, const EXCEPTION_RECORD& record) {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        const HANDLE thread = threads_.at(threadId).handle;
        GetThreadContext(thread, &context);
        const auto [kind, detail] = describe(record);
        capture_.crashes.push_back({kind, detail, threadId, symbols_->walk(thread, context)});
    }

    // --- Fils et échantillons -------------------------------------------------------

    void addThread(DWORD id, HANDLE handle) {
        Thread thread;
        thread.handle = handle;
        thread.index = capture_.threads.size();
        threads_.emplace(id, thread);
        RawThread raw;
        raw.id = id;
        raw.mayBeSystem = !capture_.threads.empty();
        raw.startMs = running_ ? elapsed() : 0.0;
        capture_.threads.push_back(std::move(raw));
    }

    void closeThread(DWORD id) {
        const auto known = threads_.find(id);
        if (known == threads_.end()) return;
        RawThread& raw = capture_.threads[known->second.index];
        raw.endMs = running_ ? elapsed() : 0.0;
        PWSTR name = nullptr;
        if (SUCCEEDED(GetThreadDescription(known->second.handle, &name))) {
            raw.name = toUtf8(fs::path(name));
            LocalFree(name);
        }
        threads_.erase(known);
    }

    void sample() {
        const auto now = Clock::now();
        const double interval = milliseconds(now - lastSample_);
        lastSample_ = now;
        const double time = elapsed();
        const double ticksPerMs =
            static_cast<double>(__rdtsc() - startTicks_) / std::max(time, 1.0);
        ++capture_.samples;
        for (auto& [id, thread] : threads_) {
            ULONG64 cycles = 0;
            if (!QueryThreadCycleTime(thread.handle, &cycles)) continue;
            const auto spent = static_cast<double>(cycles - thread.cycles);
            thread.cycles = cycles;
            constexpr double kIdle = 30000;  // Coût de notre propre observation.
            // Le fil est à l'arrêt pendant qu'on l'observe : ce temps n'est pas une attente.
            const auto before = Clock::now();
            if (spent > kIdle || !thread.stack) observe(thread);
            const double observed = milliseconds(Clock::now() - before);
            if (!thread.stack) continue;
            const double cpu =
                spent > kIdle ? std::min(interval, spent / std::max(ticksPerMs, 1.0)) : 0.0;
            const double wait = std::max(0.0, interval - cpu - thread.observedMs);
            thread.observedMs = observed;
            RawThread& raw = capture_.threads[thread.index];
            RawStack& stack = capture_.stacks[*thread.stack];
            stack.cpuMs += cpu;
            stack.waitMs += wait;
            raw.cpuMs += cpu;
            raw.waitMs += wait;
            if (cpu > 0) raw.activity.emplace_back(time, cpu);
            raw.stacks.insert(*thread.stack);
        }
    }

    void observe(Thread& thread) {
        if (SuspendThread(thread.handle) == static_cast<DWORD>(-1)) return;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(thread.handle, &context)) {
            auto frames = symbols_->walk(thread.handle, context);
            if (!frames.empty()) thread.stack = intern(std::move(frames));
        }
        ResumeThread(thread.handle);
    }

    std::size_t intern(std::vector<std::uint64_t> frames) {
        const auto [known, inserted] = stacks_.try_emplace(frames, capture_.stacks.size());
        if (inserted) {
            RawStack stack;
            stack.frames = std::move(frames);
            capture_.stacks.push_back(std::move(stack));
        }
        return known->second;
    }

    void collectAllocations() {
        const agent::Table* table = table_.get();
        if (table == nullptr || table->ready.load() != agent::kReady) {
            capture_.notes.emplace_back(
                "Allocations non mesurées : agent absent ou refusé par le programme");
            return;
        }
        addAllocations(*table, capture_);
    }

    const CaptureOptions& options_;
    SharedTable table_;
    UniqueHandle process_;
    std::optional<Symbolizer> symbols_;
    Capture capture_;
    std::map<DWORD, Thread> threads_;
    std::map<std::vector<std::uint64_t>, std::size_t> stacks_;
    std::uint64_t entryPoint_ = 0;
    std::uint8_t entryByte_ = 0;
    CONTEXT entryContext_{};
    bool loadingAgent_ = false;
    bool running_ = false;
    bool finished_ = false;
    Clock::time_point start_;
    Clock::time_point lastSample_;
    std::uint64_t startTicks_ = 0;
};

}  // namespace

Capture captureProgram(const CaptureOptions& options) {
    return Debugger(options).run();
}

}  // namespace dragon_eyes
