// Ce qu'il advient d'une variable à l'endroit où elle est mentionnée.
#pragma once

#include <span>
#include <vector>

#include "parser/clang_support.hpp"

namespace dragon_eyes {

struct Usage {
    bool mutated = false;
    bool escaped = false;  ///< Le pointeur est transmis ou stocké ailleurs.
    bool freed = false;
    bool compared = false;  ///< La valeur est examinée, et pas seulement testée à nul.
};

/// `ancestors` : expressions englobantes, de la plus externe à la plus proche.
Usage classifyUsage(CXCursor reference, const std::vector<CXCursor>& ancestors,
                    const TuContext& context);

/// Vrai si l'expression forme une instruction à elle seule. `(void)f()` ne compte pas : le
/// résultat est ignoré en connaissance de cause.
bool isStatement(std::span<const CXCursor> ancestors, bool inCondition);

/// Vrai si la mention ne fait que modifier la variable : `x = 1;` ou `++x;`, mais pas `y = ++x;`.
bool isPlainWrite(CXCursor reference, std::span<const CXCursor> ancestors, bool inCondition);

}  // namespace dragon_eyes
