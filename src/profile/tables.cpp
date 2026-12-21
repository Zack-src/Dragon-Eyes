#include "profile/tables.hpp"

#include <set>

namespace dragon_eyes {

void addAllocations(const agent::Table& table, Capture& capture) {
    for (const auto& slot : table.stacks) {
        const std::uint32_t depth = slot.depth.load();
        if (depth == 0 || (slot.allocations.load() == 0 && slot.waitNs.load() == 0)) continue;
        RawStack stack;
        stack.frames.assign(slot.frames, slot.frames + depth);
        stack.allocations = slot.allocations.load();
        stack.allocatedBytes = slot.allocatedBytes.load();
        stack.liveCount = slot.liveCount.load();
        stack.liveBytes = slot.liveBytes.load();
        constexpr double kNanoseconds = 1e6;
        stack.waitMs = static_cast<double>(slot.waitNs.load()) / kNanoseconds;
        capture.stacks.push_back(std::move(stack));
    }
    capture.peakBytes = table.peakBytes.load();
    if (const auto lost = table.lost.load(); lost > 0) {
        capture.notes.push_back(std::to_string(lost) +
                                " évènement(s) non enregistré(s) : programme trop volumineux, les "
                                "totaux d'allocation sont sous-estimés");
    }
}

std::vector<std::uint64_t> capturedAddresses(const Capture& capture) {
    std::set<std::uint64_t> addresses;
    for (const auto& stack : capture.stacks) {
        addresses.insert(stack.frames.begin(), stack.frames.end());
    }
    for (const auto& crash : capture.crashes) {
        addresses.insert(crash.frames.begin(), crash.frames.end());
    }
    return {addresses.begin(), addresses.end()};
}

}  // namespace dragon_eyes
