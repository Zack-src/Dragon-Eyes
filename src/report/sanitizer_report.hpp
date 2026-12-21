// Présentation des erreurs trouvées par `dragon-eyes sanitize`.
#pragma once

#include <ostream>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

void writeSanitizer(const SanitizerRun& run, std::ostream& out, bool colors);

}  // namespace dragon_eyes
