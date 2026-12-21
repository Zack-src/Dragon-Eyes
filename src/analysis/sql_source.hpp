// Requêtes écrites dans le code, avec les appels qui les exécutent. Seuls les textes écrits en
// entier sont reconnus : au moindre doute, les règles qui s'en servent se taisent.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "analysis/engine.hpp"
#include "util/sql.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes::sql {

using Words = std::vector<SqlWord>;

inline constexpr std::size_t kNone = static_cast<std::size_t>(-1);

/// Un fichier découpé, avec ses parenthèses et accolades appariées.
struct Source {
    std::string path;
    std::string_view text;
    LexedFile lexed;
    std::vector<std::size_t> match;  ///< Pour chaque parenthèse ou accolade, sa jumelle.

    std::string_view at(std::size_t i) const {
        return i < lexed.tokens.size() ? lexed.tokens[i].text : std::string_view{};
    }
    std::size_t size() const { return lexed.tokens.size(); }
};

Source readSource(const RuleContext& context, const std::string& path);

/// Faux si le texte ne cite aucun verbe SQL : inutile alors de le découper.
bool mayHoldSql(std::string_view text);

/// Une requête écrite d'un seul tenant dans le code.
struct Literal {
    std::size_t token = 0;
    unsigned line = 0;
    Words words;
};

std::vector<Literal> literalsOf(const Source& source);

/// Les appels (leur parenthèse ouvrante) qui exécutent le texte tel quel : sur place, ou par la
/// variable qui le reçoit. Vide si le texte est retouché, ou s'il part ailleurs.
std::vector<std::size_t> executionsOf(const Source& source, const Project& project,
                                      const Literal& literal);

/// La fonction la plus proche qui entoure la position.
const FunctionInfo* innermost(const Project& project, const std::string& file, std::size_t offset);

/// Ce qui précède, sans compter le « $ » des variables PHP.
std::size_t previous(const Source& source, std::size_t i);

/// Vrai si le texte interpole le nom : « ${nom} », « {nom} », « $nom ».
bool cites(std::string_view text, const std::string& name);

struct Statement {
    std::size_t begin = 0;
    std::size_t end = 0;  ///< Le « ; » qui la termine, ou la fin du texte.
};

/// Les instructions d'un texte : au début, après « ; » ou après « begin ».
std::vector<Statement> statementsOf(const Words& words);

/// Une écriture et la table qu'elle vise.
struct Write {
    std::string verb;
    std::string table;
    std::size_t after = 0;  ///< Le mot qui suit la table.
};

/// Vide pour une table temporaire, une variable ou un nom calculé.
std::optional<Write> writeOf(const Words& words, const Statement& statement);

bool isName(const std::string& word);

/// Tables de passage, vidées à dessein.
bool isScratchTable(const std::string& table);

/// Tests, outils, migrations et jeux de données : écritures massives voulues.
bool isSkipped(const std::string& path);

/// perf-query-in-loop.
void queryInLoopRule(const RuleContext& context);

}  // namespace dragon_eyes::sql
