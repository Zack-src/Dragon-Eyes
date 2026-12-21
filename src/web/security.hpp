// Constructions dangereuses du code web : HTML, code, requêtes et commandes bâtis à la volée.
//
// Sans suivi des valeurs, tout ce qui n'est pas manifestement fixe ou assaini est signalé.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes::web {

struct SecurityScope {
    std::string_view source;
    const std::set<std::string>& constants;  ///< Noms liés à un texte fixe.
    /// Vrai si le nom local vient du module child_process.
    std::function<bool(const std::string&)> fromShell;
};

struct Finding {
    FactKind kind;
    std::string detail;
};

/// Ce que ce nœud, pris seul, fait de dangereux.
std::vector<Finding> inspectSecurity(TSNode node, const SecurityScope& scope);

/// Vrai si la valeur est un texte ou un nombre écrit dans le code.
bool isFixedText(TSNode value, const SecurityScope& scope);

/// Vrai si la valeur ne peut venir que du code : fichiers embarqués, ou texte bâti de nombres.
bool isFromSource(TSNode value, const SecurityScope& scope);

}  // namespace dragon_eyes::web
