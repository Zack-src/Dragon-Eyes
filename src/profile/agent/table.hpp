// Mémoire partagée entre Dragon-Eyes et l'agent chargé dans le programme mesuré.
//
// L'agent y écrit sans verrou ni allocation, depuis n'importe quel fil et même pendant un plantage.
// Dragon-Eyes la lit une fois le programme terminé : rien n'est perdu s'il s'arrête brutalement.
#pragma once

#include <atomic>
#include <cstdint>

namespace dragon_eyes::agent {

inline constexpr const char* kTableVariable = "DRAGON_EYES_AGENT_TABLE";
inline constexpr std::uint32_t kReady = 0xD2A60E1E;
inline constexpr std::uint32_t kMaxDepth = 48;
inline constexpr std::uint32_t kStackSlots = 1U << 18U;
inline constexpr std::uint32_t kBlockSlots = 1U << 21U;
inline constexpr std::uint32_t kSampleSlots = 1U << 20U;
inline constexpr std::uint32_t kThreadSlots = 1024;
inline constexpr std::uint32_t kModuleSlots = 512;
inline constexpr std::uint32_t kNoSlot = ~0U;

/// Pile d'appels distincte, de la fonction la plus profonde à la plus externe.
struct StackSlot {
    std::atomic<std::uint64_t> key;
    std::atomic<std::uint32_t> depth;  ///< 0 tant que les adresses ne sont pas écrites.
    std::uint64_t frames[kMaxDepth];
    std::atomic<std::uint64_t> allocations;
    std::atomic<std::uint64_t> allocatedBytes;
    std::atomic<std::uint64_t> liveCount;
    std::atomic<std::uint64_t> liveBytes;
    std::atomic<std::uint64_t> waitNs;
};

/// Bloc alloué et pas encore libéré.
struct BlockSlot {
    std::atomic<std::uint64_t> address;
    std::uint64_t size;
    std::uint32_t stack;
};

struct SampleSlot {
    std::uint64_t timeNs;
    std::uint32_t thread;
    std::uint32_t stack;
};

struct ThreadSlot {
    std::uint64_t id;
    std::uint64_t startNs;
    std::uint64_t endNs;  ///< 0 si le fil tournait encore à la fin.
    std::uint64_t cpuNs;
    std::uint64_t waitNs;
    std::uint32_t waitStack;  ///< Dernière attente, plus un. 0 : aucune.
    char name[16];
};

struct ModuleSlot {
    std::uint64_t base;
    std::uint64_t start;
    std::uint64_t end;
    char path[512];
};

struct CrashSlot {
    std::atomic<std::uint32_t> depth;  ///< 0 : pas de plantage.
    std::int32_t signal;
    std::int32_t code;
    std::uint64_t address;
    std::uint64_t thread;
    std::uint64_t frames[kMaxDepth];
};

/// Les échantillons, fils, modules et plantages ne sont remplis que par l'agent Linux : sous
/// Windows, Dragon-Eyes les observe de l'extérieur en tant que débogueur.
struct Table {
    std::atomic<std::uint32_t> ready;
    std::uint32_t ignoreAllocations;  ///< Écrit par Dragon-Eyes avant le lancement.
    std::atomic<std::uint64_t> liveBytes;
    std::atomic<std::uint64_t> peakBytes;
    std::atomic<std::uint64_t> lost;  ///< Évènements perdus, faute de place.
    std::atomic<std::uint32_t> samples;
    std::atomic<std::uint32_t> ownSamples;  ///< Échantillons tombés dans l'agent lui-même.
    std::atomic<std::uint32_t> threads;
    std::atomic<std::uint32_t> modules;
    std::uint64_t startNs;
    CrashSlot crash;
    StackSlot stacks[kStackSlots];
    BlockSlot blocks[kBlockSlots];
    SampleSlot sampleSlots[kSampleSlots];
    ThreadSlot threadSlots[kThreadSlots];
    ModuleSlot moduleSlots[kModuleSlots];
};

inline std::uint64_t mix(std::uint64_t value) {
    value ^= value >> 33U;
    value *= 0xff51afd7ed558ccdULL;
    value ^= value >> 33U;
    value *= 0xc4ceb9fe1a85ec53ULL;
    return value ^ (value >> 33U);
}

inline std::uint64_t addressOf(const void* pointer) {
    return reinterpret_cast<std::uint64_t>(pointer);  // dragon-eyes-ignore: simple numéro.
}

/// Emplacement de la pile, créé au besoin. kNoSlot si la table est pleine.
inline std::uint32_t internStack(Table& table, const std::uint64_t* frames, std::uint32_t depth) {
    if (depth == 0) return kNoSlot;
    if (depth > kMaxDepth) depth = kMaxDepth;
    std::uint64_t key = depth;
    for (std::uint32_t i = 0; i < depth; ++i) key = mix(key ^ frames[i]) + i;
    if (key == 0) key = 1;
    constexpr std::uint32_t kProbes = 64;
    for (std::uint32_t probe = 0; probe < kProbes; ++probe) {
        const auto index = static_cast<std::uint32_t>((key + probe) % kStackSlots);
        StackSlot& slot = table.stacks[index];
        std::uint64_t current = slot.key.load(std::memory_order_acquire);
        if (current == 0 && slot.key.compare_exchange_strong(current, key)) {
            for (std::uint32_t i = 0; i < depth; ++i) slot.frames[i] = frames[i];
            slot.depth.store(depth, std::memory_order_release);
            return index;
        }
        if (current == key) return index;
    }
    table.lost.fetch_add(1, std::memory_order_relaxed);
    return kNoSlot;
}

/// Un bloc occupe l'une des `kWays` places qui suivent la position donnée par son adresse. Les
/// examiner toutes à chaque recherche dispense de marquer les places libérées.
inline constexpr std::uint32_t kWays = 32;

inline BlockSlot& blockSlot(Table& table, std::uint64_t address, std::uint32_t way) {
    return table.blocks[(mix(address) + way) % kBlockSlots];
}

inline void recordAllocation(Table& table, const void* pointer, std::uint64_t size,
                             std::uint32_t stack) {
    if (stack == kNoSlot) return;
    const auto address = addressOf(pointer);
    StackSlot& site = table.stacks[stack];
    site.allocations.fetch_add(1, std::memory_order_relaxed);
    site.allocatedBytes.fetch_add(size, std::memory_order_relaxed);
    for (std::uint32_t way = 0; way < kWays; ++way) {
        BlockSlot& block = blockSlot(table, address, way);
        std::uint64_t expected = 0;
        if (!block.address.compare_exchange_strong(expected, address)) continue;
        block.size = size;
        block.stack = stack;
        site.liveCount.fetch_add(1, std::memory_order_relaxed);
        site.liveBytes.fetch_add(size, std::memory_order_relaxed);
        const std::uint64_t live = table.liveBytes.fetch_add(size) + size;
        std::uint64_t peak = table.peakBytes.load(std::memory_order_relaxed);
        while (live > peak && !table.peakBytes.compare_exchange_weak(peak, live)) {
        }
        return;
    }
    table.lost.fetch_add(1, std::memory_order_relaxed);
}

/// À appeler avant la libération réelle : ensuite, l'adresse peut déjà resservir ailleurs.
inline void recordFree(Table& table, const void* pointer) {
    if (pointer == nullptr) return;
    const auto address = addressOf(pointer);
    for (std::uint32_t way = 0; way < kWays; ++way) {
        BlockSlot& block = blockSlot(table, address, way);
        if (block.address.load(std::memory_order_relaxed) != address) continue;
        StackSlot& site = table.stacks[block.stack];
        site.liveCount.fetch_sub(1, std::memory_order_relaxed);
        site.liveBytes.fetch_sub(block.size, std::memory_order_relaxed);
        table.liveBytes.fetch_sub(block.size, std::memory_order_relaxed);
        block.address.store(0, std::memory_order_release);
        return;
    }
}

}  // namespace dragon_eyes::agent
