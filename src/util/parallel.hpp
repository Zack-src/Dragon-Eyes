// Répartition d'un travail sur plusieurs fils.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace dragon_eyes {

/// Appelle `work(0)` à `work(count - 1)`. `jobs` à 0 : autant de fils que de cœurs.
template <typename Work>
void parallelFor(std::size_t count, unsigned jobs, const Work& work) {
    if (jobs == 0) jobs = std::max(1U, std::thread::hardware_concurrency());
    std::atomic<std::size_t> next{0};
    std::vector<std::jthread> workers;
    for (std::size_t i = 0; i < std::min<std::size_t>(jobs, count); ++i) {
        workers.emplace_back([&] {
            for (std::size_t index = next++; index < count; index = next++) work(index);
        });
    }
}

}  // namespace dragon_eyes
