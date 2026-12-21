// Exécution mesurée d'un programme. Seul module de Dragon-Eyes qui lance le code de l'utilisateur.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

struct CaptureOptions {
    std::vector<std::string> command;  ///< Programme, puis ses arguments.
    unsigned durationSeconds = 0;      ///< 0 : jusqu'à la fin du programme.
    bool allocations = true;
};

/// Pile d'adresses, de la fonction la plus profonde à la plus externe, et ce qui s'y est passé.
struct RawStack {
    std::vector<std::uint64_t> frames;
    double cpuMs = 0.0;
    double waitMs = 0.0;
    std::uint64_t allocations = 0;
    std::uint64_t allocatedBytes = 0;
    std::uint64_t liveCount = 0;
    std::uint64_t liveBytes = 0;
};

struct RawThread {
    std::uint64_t id = 0;
    std::string name;
    bool mayBeSystem = false;  ///< Peut avoir été créé par le système, sans rapport avec le code.
    double startMs = 0.0;
    double endMs = 0.0;
    double cpuMs = 0.0;
    double waitMs = 0.0;
    std::set<std::size_t> stacks;                     ///< Piles observées dans ce fil.
    std::vector<std::pair<double, double>> activity;  ///< (instant, temps processeur) en ms.
};

struct RawCrash {
    std::string kind;
    std::string detail;
    std::uint64_t threadId = 0;
    std::vector<std::uint64_t> frames;
};

struct Capture {
    int exitCode = 0;
    bool stopped = false;
    double durationMs = 0.0;
    std::uint64_t samples = 0;
    double ownMs = 0.0;  ///< Temps processeur consommé par l'agent de mesure.
    std::uint64_t peakBytes = 0;
    std::vector<RawStack> stacks;
    std::vector<RawThread> threads;
    std::vector<RawCrash> crashes;
    /// Fonctions à une adresse, la plus profonde d'abord : plusieurs en cas d'extension en ligne.
    std::unordered_map<std::uint64_t, std::vector<StackFrame>> symbols;
    std::vector<std::string> notes;
};

/// Lance le programme et attend sa fin. Lève std::runtime_error s'il ne peut pas être mesuré.
Capture captureProgram(const CaptureOptions& options);

/// Adresses présentes dans les piles et les plantages, sans doublon.
std::vector<std::uint64_t> capturedAddresses(const Capture& capture);

}  // namespace dragon_eyes
