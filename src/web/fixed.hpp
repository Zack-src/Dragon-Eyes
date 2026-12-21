// Preuve qu'un texte ne vient que du code : sert à taire le signalement d'une requête assemblée
// dont aucun morceau ne peut varier. Au moindre doute, le signalement reste.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

namespace dragon_eyes::web {

/// Paramètre dont la preuve dépend : il faut alors que tous les appelants donnent du fixe.
struct Need {
    unsigned function = 0;  ///< Premier octet de la fonction.
    unsigned parameter = 0;
    std::string key;  ///< Propriété déstructurée, ou rien.
    auto operator<=>(const Need&) const = default;
};

struct Proof {
    bool unknown = false;
    std::vector<Need> needs;

    void add(const Proof& other);
};

struct ArgumentProof {
    Proof whole;
    std::map<std::string, Proof> properties;  ///< D'un objet écrit sur place.
    bool object = false;
};

struct CallProof {
    std::string object;
    std::string name;
    std::vector<ArgumentProof> arguments;
};

struct QueryProof {
    unsigned line = 0;
    unsigned column = 0;
    Proof proof;
};

struct Proofs {
    std::vector<QueryProof> queries;
    std::vector<CallProof> calls;
    std::vector<std::string> mentions;  ///< Noms lus autrement que pour les appeler.
};

/// Parcourt un fichier entier. `queries` désigne les textes dont la preuve est demandée.
Proofs proveQueries(TSNode root, std::string_view source, const std::vector<TSNode>& queries);

}  // namespace dragon_eyes::web
