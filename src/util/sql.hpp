// Découpage léger du SQL, pour les schémas comme pour les requêtes écrites dans le code.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace dragon_eyes {

struct SqlWord {
    std::string text;  ///< En minuscules, sans guillemets. Une chaîne devient « ' ».
    unsigned line = 1;
};

/// Mots et signes, commentaires écartés.
std::vector<SqlWord> splitSql(std::string_view text);

/// Réunit « [ nom ] » (SQL Server) en un seul mot.
void joinBrackets(std::vector<SqlWord>& words);

}  // namespace dragon_eyes
