// Exécution d'un programme compilé avec un sanitizer, et récupération de ses rapports.
#pragma once

#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

/// Lance la commande et attend sa fin. Les programmes qu'elle lance à son tour (ctest, script)
/// sont couverts aussi. Lève std::runtime_error si elle ne démarre pas.
SanitizerRun runSanitized(const std::vector<std::string>& command, unsigned durationSeconds,
                          const Project& project);

}  // namespace dragon_eyes
