// Agent Linux, chargé par LD_PRELOAD : échantillonnage, allocations, fils et plantages.
//
// Il s'exécute dans le programme mesuré, y compris dans des gestionnaires de signaux : aucune
// allocation, aucun verrou, aucune exception.
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>

#include "profile/agent/table.hpp"

// Allocateur de la glibc, toujours accessible sous ces noms.
extern "C" {
void* __libc_malloc(std::size_t);
void* __libc_calloc(std::size_t, std::size_t);
void* __libc_realloc(void*, std::size_t);
void* __libc_memalign(std::size_t, std::size_t);
void __libc_free(void*);
}

namespace {

using namespace dragon_eyes::agent;

// Les fonctions remplacées ont une signature imposée : leur état ne peut être que global.
Table* table = nullptr;  // dragon-eyes-ignore
// Le modèle initial-exec garantit un accès sans allocation.
#define AGENT_LOCAL thread_local __attribute__((tls_model("initial-exec")))
/// Évite de se mesurer soi-même.
AGENT_LOCAL bool inside = false;                  // dragon-eyes-ignore
AGENT_LOCAL std::uint32_t threadIndex = kNoSlot;  // dragon-eyes-ignore
pthread_key_t threadEnd;                          // dragon-eyes-ignore

struct Guard {
    Guard() { inside = true; }
    ~Guard() { inside = false; }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
};

std::uint64_t clockNs(clockid_t clock) {
    timespec now{};
    clock_gettime(clock, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000000000ULL +
           static_cast<std::uint64_t>(now.tv_nsec);
}

/// Pile de l'appelant du remplaçant.
__attribute__((noinline)) std::uint32_t callerStack() {
    constexpr int kSkipped = 2;                      // Cette fonction et le remplaçant.
    std::array<void*, kMaxDepth + kSkipped> frames;  // Non initialisé : appelé très souvent.
    const int depth = backtrace(frames.data(), kMaxDepth + kSkipped) - kSkipped;
    std::array<std::uint64_t, kMaxDepth> addresses;
    for (int i = 0; i < depth; ++i) {
        addresses[i] = addressOf(frames[i + kSkipped]) - 1;
    }
    return internStack(*table, addresses.data(), depth > 0 ? static_cast<std::uint32_t>(depth) : 0);
}

std::uint64_t interruptedAddress(const void* context) {
    const auto& registers = static_cast<const ucontext_t*>(context)->uc_mcontext;
#if defined(__x86_64__)
    return static_cast<std::uint64_t>(registers.gregs[REG_RIP]);
#elif defined(__aarch64__)
    return registers.pc;
#else
    (void)registers;
    return 0;
#endif
}

/// Pile du code interrompu par un signal, sans les trames du gestionnaire.
std::uint32_t interruptedStack(const void* context, std::uint64_t* addresses) {
    constexpr int kHandler = 6;
    std::array<void*, kMaxDepth + kHandler> frames;
    const int depth = backtrace(frames.data(), kMaxDepth + kHandler);
    const std::uint64_t address = interruptedAddress(context);
    int first = 0;
    while (first < depth && addressOf(frames[first]) != address) ++first;
    if (first == depth) {
        addresses[0] = address;
        return 1;
    }
    std::uint32_t count = 0;
    for (int i = first; i < depth && count < kMaxDepth; ++i) {
        addresses[count] = addressOf(frames[i]) - (i == first ? 0 : 1);
        ++count;
    }
    return count;
}

// --- Échantillonnage ----------------------------------------------------------------

void onSample(int, siginfo_t*, void* context) {
    if (table == nullptr) return;
    if (inside) {
        table->ownSamples.fetch_add(1);
        return;
    }
    const int savedError = errno;
    const Guard guard;
    std::array<std::uint64_t, kMaxDepth> addresses;
    const std::uint32_t stack =
        internStack(*table, addresses.data(), interruptedStack(context, addresses.data()));
    const std::uint32_t index = table->samples.fetch_add(1);
    if (stack != kNoSlot && index < kSampleSlots) {
        table->sampleSlots[index] = {clockNs(CLOCK_MONOTONIC), threadIndex, stack};
    }
    if (threadIndex < kThreadSlots) {
        table->threadSlots[threadIndex].cpuNs = clockNs(CLOCK_THREAD_CPUTIME_ID);
    }
    errno = savedError;
}

// --- Modules ------------------------------------------------------------------------

int recordModule(dl_phdr_info* info, std::size_t, void*) {
    std::uint64_t start = ~0ULL;
    std::uint64_t end = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& segment = info->dlpi_phdr[i];
        if (segment.p_type != PT_LOAD) continue;
        const std::uint64_t address = info->dlpi_addr + segment.p_vaddr;
        if (address < start) start = address;
        if (address + segment.p_memsz > end) end = address + segment.p_memsz;
    }
    const std::uint32_t known = table->modules.load();
    for (std::uint32_t i = 0; i < known && i < kModuleSlots; ++i) {
        if (table->moduleSlots[i].start == start) return 0;
    }
    const std::uint32_t index = table->modules.fetch_add(1);
    if (index >= kModuleSlots) return 1;
    ModuleSlot& module = table->moduleSlots[index];
    module.base = info->dlpi_addr;
    module.start = start;
    module.end = end;
    if (info->dlpi_name != nullptr && info->dlpi_name[0] != '\0') {
        snprintf(module.path, sizeof(module.path), "%s", info->dlpi_name);
    } else if (readlink("/proc/self/exe", module.path, sizeof(module.path) - 1) < 0) {
        module.path[0] = '\0';
    }
    return 0;
}

// --- Fils ---------------------------------------------------------------------------

/// Un débordement de pile ne laisse pas de place au gestionnaire : il lui faut la sienne.
void installSignalStack() {
    constexpr std::size_t kSize = 128UL * 1024UL;
    void* memory = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) return;
    stack_t stack{};
    stack.ss_sp = memory;
    stack.ss_size = kSize;
    sigaltstack(&stack, nullptr);
}

void beginThread() {
    threadIndex = table->threads.fetch_add(1);
    installSignalStack();
    if (threadIndex >= kThreadSlots) return;
    ThreadSlot& slot = table->threadSlots[threadIndex];
    slot.id = static_cast<std::uint64_t>(syscall(SYS_gettid));
    slot.startNs = clockNs(CLOCK_MONOTONIC);
    pthread_setspecific(threadEnd, table);  // Non nul : le destructeur sera appelé.
}

void endThread(void*) {
    if (table == nullptr || threadIndex >= kThreadSlots) return;
    ThreadSlot& slot = table->threadSlots[threadIndex];
    slot.endNs = clockNs(CLOCK_MONOTONIC);
    slot.cpuNs = clockNs(CLOCK_THREAD_CPUTIME_ID);
    pthread_getname_np(pthread_self(), slot.name, sizeof(slot.name));
}

struct ThreadStart {
    void* (*function)(void*);
    void* argument;
};

void* runThread(void* data) {
    const ThreadStart start = *static_cast<ThreadStart*>(data);
    __libc_free(data);
    {
        const Guard guard;
        beginThread();
    }
    return start.function(start.argument);
}

// --- Attentes -----------------------------------------------------------------------

template <typename Function>
Function next(const char* name) {
    return reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));  // dragon-eyes-ignore
}

/// Temps passé bloqué, attribué à la pile de l'appelant.
void recordWait(std::uint64_t startNs, std::uint32_t stack) {
    const std::uint64_t waited = clockNs(CLOCK_MONOTONIC) - startNs;
    if (stack != kNoSlot) table->stacks[stack].waitNs.fetch_add(waited);
    if (threadIndex >= kThreadSlots) return;
    ThreadSlot& slot = table->threadSlots[threadIndex];
    slot.waitNs += waited;
    if (stack != kNoSlot) slot.waitStack = stack + 1;
}

// --- Plantages ----------------------------------------------------------------------

void onCrash(int signal, siginfo_t* info, void* context) {
    inside = true;
    CrashSlot& crash = table->crash;
    if (crash.depth.load() == 0) {
        crash.signal = signal;
        crash.code = info->si_code;
        crash.address = addressOf(info->si_addr);
        crash.thread = static_cast<std::uint64_t>(syscall(SYS_gettid));
        const std::uint32_t depth = interruptedStack(context, crash.frames);
        dl_iterate_phdr(recordModule, nullptr);
        crash.depth.store(depth);
    }
    // SA_RESETHAND a rétabli l'action par défaut : l'instruction fautive, réexécutée, termine le
    // programme comme sans l'agent. Un signal envoyé de l'extérieur doit être relancé.
    if (info->si_code <= 0 && signal != SIGABRT) raise(signal);
}

void installHandlers() {
    struct sigaction action {};
    action.sa_sigaction = onCrash;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | static_cast<int>(SA_RESETHAND);
    for (const int signal : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) {
        sigaction(signal, &action, nullptr);
    }
    action.sa_sigaction = onSample;
    action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
    sigaction(SIGPROF, &action, nullptr);
}

__attribute__((constructor)) void start() {
    const char* path = getenv(kTableVariable);
    if (path == nullptr) return;
    const Guard guard;
    const int file = open(path, O_RDWR | O_CLOEXEC);
    // Les programmes lancés par celui-ci ne sont pas mesurés.
    unsetenv(kTableVariable);
    unsetenv("LD_PRELOAD");
    if (file < 0) return;
    void* memory = mmap(nullptr, sizeof(Table), PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    close(file);
    if (memory == MAP_FAILED) return;
    std::array<void*, 4> warmUp;
    backtrace(warmUp.data(),
              warmUp.size());  // Charge libgcc_s maintenant, pas dans un gestionnaire de signal.
    pthread_key_create(&threadEnd, endThread);
    table = static_cast<Table*>(memory);
    table->startNs = clockNs(CLOCK_MONOTONIC);
    beginThread();
    dl_iterate_phdr(recordModule, nullptr);
    pthread_atfork(nullptr, nullptr, [] { table = nullptr; });
    installHandlers();
    constexpr suseconds_t kIntervalUs = 1000;
    const itimerval timer{{0, kIntervalUs}, {0, kIntervalUs}};
    setitimer(ITIMER_PROF, &timer, nullptr);
    table->ready.store(kReady);
}

__attribute__((destructor)) void stop() {
    if (table == nullptr) return;
    const Guard guard;
    const itimerval timer{};
    setitimer(ITIMER_PROF, &timer, nullptr);
    dl_iterate_phdr(recordModule, nullptr);
    endThread(nullptr);
}

void* track(void* block, std::size_t size) {
    if (block == nullptr || table == nullptr || inside || table->ignoreAllocations != 0) {
        return block;
    }
    const int savedError = errno;
    const Guard guard;
    recordAllocation(*table, block, size, callerStack());
    errno = savedError;
    return block;
}

void forget(void* block) {
    if (block != nullptr && table != nullptr) recordFree(*table, block);
}

}  // namespace

extern "C" {

void* malloc(std::size_t size) noexcept {
    return track(__libc_malloc(size), size);
}

void* calloc(std::size_t count, std::size_t size) noexcept {
    return track(__libc_calloc(count, size), count * size);
}

void* realloc(void* old, std::size_t size) noexcept {
    forget(old);
    void* block = __libc_realloc(old, size);
    return track(block, size);
}

void* memalign(std::size_t alignment, std::size_t size) noexcept {
    return track(__libc_memalign(alignment, size), size);
}

void* aligned_alloc(std::size_t alignment, std::size_t size) noexcept {
    return track(__libc_memalign(alignment, size), size);
}

int posix_memalign(void** result, std::size_t alignment, std::size_t size) noexcept {
    void* block = track(__libc_memalign(alignment, size), size);
    if (block == nullptr) return ENOMEM;
    *result = block;
    return 0;
}

void free(void* block) noexcept {
    forget(block);
    __libc_free(block);
}

int pthread_create(pthread_t* thread, const pthread_attr_t* attributes, void* (*function)(void*),
                   void* argument) noexcept {
    static const auto real =
        next<int (*)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*)>("pthread_create");
    if (table == nullptr) return real(thread, attributes, function, argument);
    auto* start = static_cast<ThreadStart*>(__libc_malloc(sizeof(ThreadStart)));
    if (start == nullptr) return EAGAIN;
    *start = {function, argument};
    const int error = real(thread, attributes, runThread, start);
    if (error != 0) __libc_free(start);
    return error;
}

int pthread_mutex_lock(pthread_mutex_t* mutex) noexcept {
    static int (*real)(pthread_mutex_t*) = nullptr;
    if (real == nullptr) real = next<int (*)(pthread_mutex_t*)>("pthread_mutex_lock");
    // Un verrou libre ne coûte qu'une tentative ; seule l'attente est mesurée.
    if (table == nullptr || inside || pthread_mutex_trylock(mutex) == 0) {
        return table == nullptr || inside ? real(mutex) : 0;
    }
    const std::uint64_t start = clockNs(CLOCK_MONOTONIC);
    const int error = real(mutex);
    const Guard guard;
    recordWait(start, callerStack());
    return error;
}

int pthread_join(pthread_t thread, void** result) {
    static const auto real = next<int (*)(pthread_t, void**)>("pthread_join");
    if (table == nullptr) return real(thread, result);
    const std::uint64_t start = clockNs(CLOCK_MONOTONIC);
    const int error = real(thread, result);
    const Guard guard;
    recordWait(start, callerStack());
    return error;
}

int nanosleep(const timespec* duration, timespec* remaining) {
    static const auto real = next<int (*)(const timespec*, timespec*)>("nanosleep");
    if (table == nullptr) return real(duration, remaining);
    const std::uint64_t start = clockNs(CLOCK_MONOTONIC);
    const int result = real(duration, remaining);
    const int savedError = errno;
    const Guard guard;
    recordWait(start, callerStack());
    errno = savedError;
    return result;
}

}  // extern "C"
