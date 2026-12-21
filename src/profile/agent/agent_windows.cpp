// Agent Windows : note les allocations du programme mesuré.
//
// Chargé par Dragon-Eyes avant le point d'entrée du programme, il remplace HeapAlloc, HeapReAlloc
// et HeapFree dans la table d'importation des modules. malloc et new y aboutissent tous.
#include <windows.h>

#include <psapi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>

#include "profile/agent/table.hpp"

namespace {

using namespace dragon_eyes::agent;

// Les remplaçants ont la signature imposée par Windows : leur état ne peut être que global.
Table* table = nullptr;  // dragon-eyes-ignore
HMODULE self = nullptr;  // dragon-eyes-ignore

/// Conversions propres à ce métier : lire un module en mémoire, échanger des fonctions.
template <typename Target, typename Source>
Target as(Source source) {
    return reinterpret_cast<Target>(source);  // dragon-eyes-ignore
}

__declspec(noinline) std::uint32_t callerStack() {
    std::array<void*, kMaxDepth> frames{};
    constexpr ULONG kSkipped = 2;  // Cette fonction et le remplaçant.
    const USHORT depth = RtlCaptureStackBackTrace(kSkipped, kMaxDepth, frames.data(), nullptr);
    std::array<std::uint64_t, kMaxDepth> addresses{};
    // Une adresse de retour désigne l'instruction suivante : on recule dans l'appel lui-même.
    for (USHORT i = 0; i < depth; ++i) addresses[i] = addressOf(frames[i]) - 1;
    return internStack(*table, addresses.data(), depth);
}

__declspec(noinline) void* WINAPI trackedAlloc(HANDLE heap, DWORD flags, SIZE_T size) {
    void* block = HeapAlloc(heap, flags, size);
    if (block != nullptr) recordAllocation(*table, block, size, callerStack());
    return block;
}

__declspec(noinline) void* WINAPI trackedReAlloc(HANDLE heap, DWORD flags, void* old, SIZE_T size) {
    const SIZE_T previous = old != nullptr ? HeapSize(heap, 0, old) : 0;
    recordFree(*table, old);
    void* block = HeapReAlloc(heap, flags, old, size);
    const std::uint32_t stack = callerStack();
    if (block != nullptr) {
        recordAllocation(*table, block, size, stack);
    } else if (old != nullptr) {
        recordAllocation(*table, old, previous, stack);  // L'ancien bloc reste valable.
    }
    return block;
}

__declspec(noinline) BOOL WINAPI trackedFree(HANDLE heap, DWORD flags, void* block) {
    recordFree(*table, block);
    return HeapFree(heap, flags, block);
}

void* replacementFor(const char* name) {
    if (std::strcmp(name, "HeapAlloc") == 0) return as<void*>(&trackedAlloc);
    if (std::strcmp(name, "HeapReAlloc") == 0) return as<void*>(&trackedReAlloc);
    if (std::strcmp(name, "HeapFree") == 0) return as<void*>(&trackedFree);
    return nullptr;
}

/// Les modules du système gèrent leur propre mémoire : seul le moteur C nous intéresse.
bool isRelevant(HMODULE module) {
    if (module == self) return false;
    std::array<wchar_t, MAX_PATH> path{};
    std::array<wchar_t, MAX_PATH> windows{};
    if (GetModuleFileNameW(module, path.data(), MAX_PATH) == 0) return false;
    const UINT length = GetWindowsDirectoryW(windows.data(), MAX_PATH);
    if (length == 0 || _wcsnicmp(path.data(), windows.data(), length) != 0) return true;
    const wchar_t* slash = std::wcsrchr(path.data(), L'\\');
    const wchar_t* name = slash != nullptr ? slash + 1 : path.data();
    return _wcsnicmp(name, L"ucrtbase", 8) == 0 || _wcsnicmp(name, L"msvcr", 5) == 0;
}

void patch(HMODULE module) {
    if (!isRelevant(module)) return;
    auto* base = as<std::uint8_t*>(module);
    const auto* dos = as<const IMAGE_DOS_HEADER*>(base);
    const auto* headers = as<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& directory = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (directory.VirtualAddress == 0) return;
    const auto* import = as<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
    for (; import->Name != 0; ++import) {
        if (import->OriginalFirstThunk == 0) continue;
        const auto* names = as<const IMAGE_THUNK_DATA*>(base + import->OriginalFirstThunk);
        auto* addresses = as<IMAGE_THUNK_DATA*>(base + import->FirstThunk);
        for (; names->u1.AddressOfData != 0; ++names, ++addresses) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* entry = as<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            void* replacement = replacementFor(entry->Name);
            DWORD protection = 0;
            if (replacement == nullptr ||
                !VirtualProtect(addresses, sizeof(*addresses), PAGE_READWRITE, &protection)) {
                continue;
            }
            addresses->u1.Function = as<ULONGLONG>(replacement);
            // En cas d'échec la page reste accessible en écriture, sans conséquence ici.
            static_cast<void>(
                VirtualProtect(addresses, sizeof(*addresses), protection, &protection));
        }
    }
}

// Notification de chargement de ntdll, documentée mais absente des en-têtes du SDK.
// dragon-eyes-ignore: disposition fixée par Windows.
struct ModuleNotification {
    ULONG flags;
    const void* fullName;
    const void* baseName;
    void* base;
    ULONG size;
};
using NotificationCallback = void(CALLBACK*)(ULONG, const ModuleNotification*, void*);
using RegisterNotification = LONG(NTAPI*)(ULONG, NotificationCallback, void*, void**);

void CALLBACK onModule(ULONG reason, const ModuleNotification* notification, void*) {
    constexpr ULONG kLoaded = 1;
    if (reason == kLoaded) patch(static_cast<HMODULE>(notification->base));
}

void start() {
    std::array<char, 128> name{};
    const DWORD length =
        GetEnvironmentVariableA(kTableVariable, name.data(), static_cast<DWORD>(name.size()));
    if (length == 0 || length >= name.size()) return;
    SetEnvironmentVariableA(kTableVariable, nullptr);
    const HANDLE mapping = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name.data());
    if (mapping == nullptr) return;
    table = static_cast<Table*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    CloseHandle(mapping);
    if (table == nullptr) return;

    std::array<HMODULE, 1024> modules{};
    DWORD bytes = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), modules.data(), sizeof(modules), &bytes)) {
        const DWORD count = std::min(bytes, static_cast<DWORD>(sizeof(modules))) / sizeof(HMODULE);
        for (DWORD i = 0; i < count; ++i) patch(modules[i]);
    }
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto subscribe =
        as<RegisterNotification>(as<void*>(GetProcAddress(ntdll, "LdrRegisterDllNotification")));
    void* cookie = nullptr;
    if (subscribe != nullptr) subscribe(0, onModule, nullptr, &cookie);
    table->ready.store(kReady);
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        self = module;
        DisableThreadLibraryCalls(module);
        start();
    }
    return TRUE;
}
