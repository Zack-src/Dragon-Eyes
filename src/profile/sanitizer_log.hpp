// Lecture des rapports écrits par AddressSanitizer, LeakSanitizer, ThreadSanitizer,
// MemorySanitizer et UndefinedBehaviorSanitizer (GCC, Clang, Visual Studio).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

struct SanitizerLog {
    std::vector<SanitizerFinding> findings;
    std::vector<std::string> failures;  ///< Le sanitizer lui-même n'a pas pu fonctionner.
};

SanitizerLog parseSanitizerLog(std::string_view text);

}  // namespace dragon_eyes
