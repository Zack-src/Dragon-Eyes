// Circulation des valeurs dans une fonction web : d'où elles viennent (requête, adresse,
// paramètre, appel) et dans quelle opération dangereuse elles finissent. Les règles qui suivent
// ces valeurs d'une fonction à l'autre sont celles du C++.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes::web {

/// Argument d'un appel, propriété par propriété quand c'est un objet écrit sur place : sans cela,
/// une seule valeur saisie contaminerait tout l'objet.
struct FlowArgument {
    ValueOrigins all;
    std::map<std::string, ValueOrigins> properties;
    ValueOrigins spread;  ///< « ...reste » : peut fournir n'importe quelle propriété.
    bool object = false;
};

/// Appel dont la cible n'est connue qu'après la liaison des modules.
struct PendingCall {
    std::string object;  ///< Vide pour un nom seul.
    std::string name;
    std::vector<FlowArgument> arguments;
    ValueOrigins otherwise;  ///< Valeur rendue si la cible reste inconnue.
};

struct FunctionFlow {
    DataFlow flow;  ///< `calls` est complété à la liaison, en parallèle de `pending`.
    std::vector<PendingCall> pending;
    /// Par paramètre : les propriétés qu'il déstructure, ou rien. Chacune a son propre rang.
    std::vector<std::vector<std::string>> parameters;
};

FunctionFlow analyzeFlow(TSNode function, const std::string& path, std::string_view source);

/// Arguments rangés selon les rangs de la fonction visée.
std::vector<ValueOrigins> argumentsFor(const PendingCall& call,
                                       const std::vector<std::vector<std::string>>& parameters);

/// Remplace le résultat des appels restés sans cible par ce qu'ils transmettent.
void settleUnknownCalls(FunctionFlow& function);

}  // namespace dragon_eyes::web
