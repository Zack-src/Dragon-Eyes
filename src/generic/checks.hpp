// Appels dangereux et exceptions étouffées, d'après les listes de la fiche.
#pragma once

#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "dragon_eyes/model.hpp"
#include "generic/language.hpp"

namespace dragon_eyes::generic {

struct Finding {
    FactKind kind;
    std::string detail;
};

std::vector<Finding> inspect(TSNode node, const Language& language, std::string_view source);

}  // namespace dragon_eyes::generic
