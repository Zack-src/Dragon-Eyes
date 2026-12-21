// Défauts de gestion des comptes et des ventes que les requêtes et leur voisinage trahissent.
#include <algorithm>
#include <regex>
#include <set>

#include "analysis/queries.hpp"
#include "analysis/rules.hpp"

namespace dragon_eyes {

namespace {

using Words = std::vector<SqlWord>;

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

/// La plus large des fonctions qui entourent la position : une transaction écrite sur place
/// appartient à la route qui la lance.
const FunctionInfo* enclosing(const Project& project, const std::string& file, std::size_t offset) {
    const FunctionInfo* found = nullptr;
    for (const FunctionInfo& function : project.functions) {
        if (function.location.file != file || offset < function.startOffset ||
            offset >= function.endOffset) {
            continue;
        }
        if (!found || function.startOffset < found->startOffset) found = &function;
    }
    return found;
}

std::string_view bodyOf(const RuleContext& context, const FunctionInfo& function) {
    const std::string_view source = context.source(function.location.file);
    if (function.startOffset >= source.size()) return {};
    return source.substr(function.startOffset, function.endOffset - function.startOffset);
}

std::size_t wordAt(const Words& words, std::string_view text) {
    return static_cast<std::size_t>(std::ranges::find(words, text, &SqlWord::text) - words.begin());
}

/// Vrai si la condition, après « where », cite un nom contenant `part`.
bool filtersOn(const Words& words, std::string_view part) {
    for (std::size_t i = wordAt(words, "where") + 1; i < words.size(); ++i) {
        if (words[i].text == "returning") break;
        if (contains(words[i].text, part)) return true;
    }
    return false;
}

// --- Jetons de réinitialisation --------------------------------------------------------------

/// Tables des liens de réinitialisation : par leur nom, ou par ce qu'on y insère.
std::set<std::string> resetTables(const std::vector<Query>& queries) {
    std::set<std::string> tables;
    for (const Query& query : queries) {
        if (query.words.front().text != "insert" || query.words[1].text != "into") continue;
        const std::string& table = query.words[2].text;
        if (contains(table, "reset") || query.text.find("reset") != std::string_view::npos) {
            tables.insert(table);
        }
    }
    return tables;
}

/// « update t set password... = <valeur liée> ». Un texte fixe désactive le compte.
bool changesPassword(const Words& words) {
    if (words.front().text != "update") return false;
    const std::size_t end = wordAt(words, "where");
    for (std::size_t i = wordAt(words, "set") + 1; i + 2 < std::min(end, words.size()); ++i) {
        const std::string& name = words[i].text;
        if ((contains(name, "password") || contains(name, "passwd")) && words[i + 1].text == "=" &&
            words[i + 2].text != "'") {
            return true;
        }
    }
    return false;
}

/// Retire les liens du compte entier, et non le seul lien présenté.
bool revokes(const Words& words, const std::set<std::string>& tables) {
    const std::string& verb = words.front().text;
    if (verb != "update" && verb != "delete") return false;
    const std::string& table = words[verb == "update" ? 1 : 2].text;
    return tables.contains(table) && filtersOn(words, "user");
}

void resetTokenRule(const RuleContext& context) {
    const std::vector<Query> queries = queriesOf(context);
    const std::set<std::string> tables = resetTables(queries);
    if (tables.empty()) return;
    for (const Query& query : queries) {
        if (isAuxiliary(query.file) || !changesPassword(query.words)) continue;
        const FunctionInfo* function = enclosing(context.project(), query.file, query.offset);
        if (!function) continue;
        const bool revoked = std::ranges::any_of(queries, [&](const Query& other) {
            return other.file == query.file && other.offset >= function->startOffset &&
                   other.offset < function->endOffset && revokes(other.words, tables);
        });
        if (revoked) continue;
        context.report({query.file, query.line, 1},
                       "Mot de passe changé sans annuler les liens de réinitialisation : un lien "
                       "déjà émis permet de le changer à nouveau",
                       "Supprimer ou marquer utilisés tous les jetons de ce compte", function->id);
    }
}

// --- Codes en majuscules ---------------------------------------------------------------------

/// Fonctions qui tirent leurs caractères d'un alphabet sans minuscule.
std::set<std::string> uppercaseGenerators(const RuleContext& context) {
    static const std::regex alphabet(R"(['"`](?=[0-9]*[A-Z])[A-Z0-9]{20,}['"`])");
    std::set<std::string> names;
    for (const FunctionInfo& function : context.project().functions) {
        const std::string_view body = bodyOf(context, function);
        if (std::regex_search(body.begin(), body.end(), alphabet)) names.insert(function.name);
    }
    return names;
}

bool mentions(std::string_view body, const std::set<std::string>& names) {
    return std::ranges::any_of(names, [&](const std::string& name) {
        return body.find(name) != std::string_view::npos;
    });
}

/// Tables où les codes produits sont rangés.
std::set<std::string> codeTables(const RuleContext& context, const std::vector<Query>& queries,
                                 const std::set<std::string>& generators) {
    std::set<std::string> tables;
    for (const Query& query : queries) {
        if (query.words.front().text != "insert" || isAuxiliary(query.file)) continue;
        const FunctionInfo* function = enclosing(context.project(), query.file, query.offset);
        if (function && mentions(bodyOf(context, *function), generators)) {
            tables.insert(query.words[2].text);
        }
    }
    return tables;
}

/// Cherche une ligne de ces tables par son code ou son empreinte.
bool looksUpCode(const Words& words, const std::set<std::string>& tables) {
    const std::string& verb = words.front().text;
    if (verb != "select" && verb != "update") return false;
    const auto cited = tablesOf(words);
    const auto first = cited.find("");
    return first != cited.end() && tables.contains(first->second) &&
           (filtersOn(words, "hash") || filtersOn(words, "code"));
}

/// La fonction reçoit une saisie et n'en change nulle part la casse.
bool takesRawInput(std::string_view body) {
    static const std::regex input(R"(\breq(uest)?\s*\.\s*(body|query|params|form|json|args)\b)");
    static const std::regex folded("upper|lower|normali[sz]e|casefold", std::regex::icase);
    return std::regex_search(body.begin(), body.end(), input) &&
           !std::regex_search(body.begin(), body.end(), folded);
}

void caseCodeRule(const RuleContext& context) {
    const std::set<std::string> generators = uppercaseGenerators(context);
    if (generators.empty()) return;
    const std::vector<Query> queries = queriesOf(context);
    const std::set<std::string> tables = codeTables(context, queries, generators);
    for (const Query& query : queries) {
        if (!looksUpCode(query.words, tables)) continue;
        const FunctionInfo* function = enclosing(context.project(), query.file, query.offset);
        if (!function || !takesRawInput(bodyOf(context, *function))) continue;
        context.report({query.file, query.line, 1},
                       "Code produit en majuscules mais cherché tel que saisi : une saisie en "
                       "minuscules est refusée",
                       "Passer la saisie en majuscules avant de la hacher ou de la chercher",
                       function->id);
    }
}

// --- Champ masqué ailleurs -------------------------------------------------------------------

/// « 'x', a.colonne » : la colonne est livrée telle quelle sous une clé de l'objet.
bool isRawField(const Words& words, std::size_t at, const std::string& column) {
    return at >= 4 && words[at].text == column && words[at - 1].text == "." &&
           words[at - 3].text == "," && words[at - 4].text == "'" && at + 1 < words.size() &&
           (words[at + 1].text == "," || words[at + 1].text == ")");
}

/// Dans une même requête, un champ n'est livré que sous condition d'état à un endroit, et sans
/// condition à un autre.
void unguardedFieldRule(const RuleContext& context) {
    for (const Query& query : queriesOf(context)) {
        const Words& words = query.words;
        std::set<std::string> guarded;
        bool onStatus = false;
        for (std::size_t i = 0; i < words.size(); ++i) {
            if (words[i].text == "case") onStatus = false;
            if (contains(words[i].text, "status")) onStatus = true;
            if (onStatus && words[i].text == "then" && i + 4 < words.size() &&
                words[i + 2].text == "." && words[i + 4].text == "end") {
                guarded.insert(words[i + 3].text);
            }
        }
        for (const std::string& column : guarded) {
            for (std::size_t i = 0; i < words.size(); ++i) {
                if (!isRawField(words, i, column)) continue;
                context.report({query.file, query.line + words[i].line - 1, 1},
                               column + " est livré sans condition ici, alors que la même requête "
                                        "le masque selon l'état ailleurs",
                               "Appliquer la même condition, ou expliquer pourquoi elle ne vaut "
                               "pas ici");
            }
        }
    }
}

}  // namespace

void addAccountRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules, {"security-reset-token", "Liens de réinitialisation non annulés", Security,
                    Warning},
            resetTokenRule);
    addRule(rules, {"bug-case-code", "Code en majuscules cherché sans normaliser", Bug, Info},
            caseCodeRule);
    addRule(rules, {"bug-unguarded-field", "Champ masqué à un endroit, livré à un autre", Bug,
                    Warning},
            unguardedFieldRule);
}

}  // namespace dragon_eyes
