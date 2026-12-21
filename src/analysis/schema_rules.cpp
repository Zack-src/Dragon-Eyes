// Requêtes du code comparées aux unicités du schéma, quel que soit le langage : une requête
// reste un texte.
#include <algorithm>
#include <map>
#include <set>

#include "analysis/rules.hpp"
#include "util/files.hpp"
#include "util/sql.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

using Words = std::vector<SqlWord>;

struct Query {
    std::string file;
    unsigned line = 0;
    std::size_t offset = 0;
    Words words;
};

/// Les textes du code qui ressemblent à des requêtes.
std::vector<Query> queriesOf(const RuleContext& context) {
    std::vector<Query> queries;
    for (const FileInfo& file : context.project().files) {
        const LexedFile lexed = lexFile(file.path, context.source(file.path));
        for (const Token& token : lexed.tokens) {
            if (token.kind != TokenKind::String) continue;
            const auto first = token.text.find_first_of("\"'`");
            if (first == std::string_view::npos) continue;
            const auto last = token.text.rfind(token.text[first]);
            if (last <= first) continue;
            Words words = splitSql(token.text.substr(first + 1, last - first - 1));
            if (words.size() < 3) continue;
            const std::string& verb = words.front().text;
            if (verb != "select" && verb != "insert" && verb != "update" && verb != "delete") {
                continue;
            }
            queries.push_back({file.path, token.line, token.offset, std::move(words)});
        }
    }
    return queries;
}

bool is(const Words& words, std::size_t at, std::string_view text) {
    return at < words.size() && words[at].text == text;
}

/// Alias (et nom) de chaque table citée ; « » désigne la première.
std::map<std::string, std::string> tablesOf(const Words& words) {
    static const std::set<std::string> keywords{"where", "join",  "left",  "right", "inner", "on",
                                                "set",   "order", "group", "cross", "limit"};
    std::map<std::string, std::string> tables;
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
        const std::string& word = words[i].text;
        if (word != "from" && word != "join" && word != "update" && word != "into") continue;
        const std::string& table = words[i + 1].text;
        if (table == "(") continue;
        tables.try_emplace("", table);
        tables[table] = table;
        std::size_t alias = i + 2;
        if (is(words, alias, "as")) ++alias;
        if (alias < words.size() && !keywords.contains(words[alias].text) &&
            words[alias].text.size() < 4) {
            tables[words[alias].text] = table;
        }
    }
    return tables;
}

struct Column {
    std::string table;
    std::string name;
    auto operator<=>(const Column&) const = default;
};

/// La colonne écrite en `at`, « c » ou « t.c ».
Column columnAt(const Words& words, std::size_t at,
                const std::map<std::string, std::string>& tables) {
    const bool qualified = is(words, at + 1, ".") && at + 2 < words.size();
    const auto table = tables.find(qualified ? words[at].text : std::string{});
    if (table == tables.end() || at >= words.size()) return {};
    return {table->second, words[qualified ? at + 2 : at].text};
}

/// Colonnes comparées sans la casse : « lower(c) = lower(...) ».
std::vector<Column> caselessLookups(const Words& words) {
    std::vector<Column> columns;
    const auto tables = tablesOf(words);
    for (std::size_t i = 0; i + 4 < words.size(); ++i) {
        if (words[i].text != "lower" || words[i + 1].text != "(") continue;
        std::size_t close = i + 3;
        if (is(words, i + 3, ".")) close = i + 5;
        if (is(words, close, ")") && is(words, close + 1, "=") && is(words, close + 2, "lower")) {
            columns.push_back(columnAt(words, i + 2, tables));
        }
    }
    return columns;
}

/// Vrai si une clé sur la seule colonne existe, sensible ou non à la casse.
bool hasKey(const Project& project, const Column& column, bool caseless) {
    return std::ranges::any_of(project.uniqueKeys, [&](const UniqueKey& key) {
        return key.table == column.table && key.columns.size() == 1 &&
               key.columns.front() == column.name && key.caseless == caseless;
    });
}

std::string insertedTable(const Words& words) {
    return is(words, 0, "insert") && words.size() > 2 ? words[2].text : std::string{};
}

/// La recherche à montrer pour chaque colonne en défaut : de préférence celle qui voisine
/// l'insertion, là où le doublon naît.
std::map<Column, const Query*> caseDefects(const Project& project,
                                           const std::vector<Query>& queries) {
    std::map<std::string, std::set<std::string>> inserted;  // Table -> fichiers qui y insèrent.
    for (const Query& query : queries) inserted[insertedTable(query.words)].insert(query.file);
    std::map<Column, const Query*> defects;
    for (const Query& query : queries) {
        for (const Column& column : caselessLookups(query.words)) {
            const auto writers = inserted.find(column.table);
            if (writers == inserted.end() || !hasKey(project, column, false) ||
                hasKey(project, column, true)) {
                continue;
            }
            const auto [known, isNew] = defects.try_emplace(column, &query);
            if (!isNew && !writers->second.contains(known->second->file) &&
                writers->second.contains(query.file)) {
                known->second = &query;
            }
        }
    }
    return defects;
}

/// Cherchée sans la casse, mais unique avec : « Admin » et « admin » coexistent.
void caseUniqueRule(const RuleContext& context) {
    const Project& project = context.project();
    if (project.uniqueKeys.empty()) return;
    const std::vector<Query> queries = queriesOf(context);
    for (const auto& [column, query] : caseDefects(project, queries)) {
        context.report({query->file, query->line, 1},
                       column.table + "." + column.name +
                           " est cherché sans tenir compte de la casse, mais n'est unique "
                           "qu'avec : deux lignes peuvent ne différer que par elle",
                       "Créer un index unique sur lower(" + column.name + ")");
    }
}

// --- Vérifier puis insérer ------------------------------------------------------------------

/// Colonnes d'une recherche faite d'égalités seules : « where a = ? and b = ? ».
std::vector<Column> equalities(const Words& words) {
    std::vector<Column> columns;
    const auto tables = tablesOf(words);
    const auto where = std::ranges::find(words, std::string("where"), &SqlWord::text);
    if (where == words.end()) return {};
    for (auto i = static_cast<std::size_t>(where - words.begin()) + 1; i < words.size(); ++i) {
        const bool qualified = is(words, i + 1, ".");
        const std::size_t equal = i + (qualified ? 3 : 1);
        if (!is(words, equal, "=")) return {};
        columns.push_back(columnAt(words, i, tables));  // dragon-eyes-ignore: perf-missing-reserve
        std::size_t next = equal + 1;
        while (next < words.size() && words[next].text != "and") {
            // Un « or » ou une autre condition : la recherche n'est plus une simple égalité.
            if (words[next].text == "or" || words[next].text == "<") return {};
            ++next;
        }
        i = next;
    }
    return columns;
}

/// Vrai si une unicité du schéma couvre ces colonnes : la base refuserait le doublon.
bool isGuarded(const Project& project, const std::vector<Column>& columns) {
    return std::ranges::any_of(project.uniqueKeys, [&](const UniqueKey& key) {
        return std::ranges::all_of(key.columns, [&](const std::string& name) {
            return std::ranges::any_of(columns, [&](const Column& column) {
                return column.table == key.table && column.name == name;
            });
        });
    });
}

bool locksRows(const Words& words) {
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
        const std::string& next = words[i + 1].text;
        if (words[i].text == "for" && (next == "update" || next == "share" || next == "no")) {
            return true;
        }
        if (words[i].text == "on" && next == "conflict") return true;
    }
    return false;
}

void checkFunction(const RuleContext& context, const FunctionInfo& function,
                   const std::vector<const Query*>& queries) {
    if (std::ranges::any_of(queries, [](const Query* q) { return locksRows(q->words); })) return;
    for (const Query* lookup : queries) {
        // Un « count(*) » vérifie un quota, pas l'existence d'un doublon.
        if (lookup->words.front().text != "select" || is(lookup->words, 1, "count")) continue;
        const std::vector<Column> columns = equalities(lookup->words);
        if (columns.empty() || isGuarded(context.project(), columns)) continue;
        const std::string& table = columns.front().table;
        const bool inserts = std::ranges::any_of(queries, [&](const Query* query) {
            return query->offset > lookup->offset && insertedTable(query->words) == table;
        });
        if (!inserts) continue;
        context.report({lookup->file, lookup->line, 1},
                       "Recherche puis insertion dans " + table +
                           " sans unicité : deux requêtes simultanées insèrent toutes les deux",
                       "Ajouter une contrainte d'unicité, ou verrouiller dans une transaction",
                       function.id);
    }
}

void checkThenInsertRule(const RuleContext& context) {
    // Sans schéma, rien ne dit ce qui est unique.
    if (context.project().uniqueKeys.empty()) return;
    const std::vector<Query> queries = queriesOf(context);
    for (const FunctionInfo& function : context.project().functions) {
        std::vector<const Query*> own;
        for (const Query& query : queries) {
            if (query.file == function.location.file && query.offset >= function.startOffset &&
                query.offset < function.endOffset) {
                own.push_back(&query);
            }
        }
        if (own.size() > 1) checkFunction(context, function, own);
    }
}

}  // namespace

void addSchemaRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules, {"bug-case-unique", "Unicité sensible à la casse, recherche insensible", Bug,
                    Warning},
            caseUniqueRule);
    addRule(rules, {"bug-check-then-insert", "Vérification puis insertion sans unicité", Bug, Info},
            checkThenInsertRule);
}

}  // namespace dragon_eyes
