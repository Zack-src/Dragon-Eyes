// Appels dangereux et exceptions étouffées, d'après les listes de la fiche.
#pragma once

#include <string>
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

/// Un appel, quelle que soit la forme que lui donne la grammaire.
struct CallSite {
    std::string object;  ///< Vide pour un nom seul.
    std::string name;
    TSNode arguments{};
};

/// Vrai si le nœud est un appel, alors décrit dans `call`.
bool asCall(TSNode node, const Language& language, std::string_view source, CallSite& call);

std::vector<Finding> inspect(TSNode node, const Language& language, std::string_view source);

}  // namespace dragon_eyes::generic
