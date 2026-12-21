// Requêtes SQL écrites dans le code, quel que soit le langage : une requête reste un texte.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "analysis/engine.hpp"
#include "util/sql.hpp"

namespace dragon_eyes {

struct Query {
    std::string file;
    unsigned line = 0;
    std::size_t offset = 0;
    std::string_view text;  ///< Sans ses guillemets.
    std::vector<SqlWord> words;
};

/// Les textes du code qui ressemblent à des requêtes.
std::vector<Query> queriesOf(const RuleContext& context);

/// Alias (et nom) de chaque table citée ; « » désigne la première.
std::map<std::string, std::string> tablesOf(const std::vector<SqlWord>& words);

}  // namespace dragon_eyes
