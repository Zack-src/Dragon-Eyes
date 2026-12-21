// Règles propres à React : hooks, listes et composants.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes::web {

struct ReactFinding {
    FactKind kind;
    TSNode node;
    std::string detail;
};

/// Composant (« Carte ») ou hook (« useCarte ») : les hooks n'ont de sens que là.
bool isComponentOrHook(std::string_view name);

/// Ce qui se juge sur la fonction entière d'un composant ou d'un hook.
std::vector<ReactFinding> inspectComponent(TSNode function, std::string_view source);

/// Ce qui se juge sur un appel seul : effet asynchrone, liste sans clé.
std::vector<ReactFinding> inspectReactCall(TSNode call, std::string_view source);

}  // namespace dragon_eyes::web
