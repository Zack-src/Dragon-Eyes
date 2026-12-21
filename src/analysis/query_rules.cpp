// Requêtes d'écriture : sans filtre, sans transaction, ou vers une colonne que le schéma ne
// connaît pas.
#include <algorithm>
#include <iterator>
#include <map>
#include <regex>
#include <set>

#include "analysis/rules.hpp"
#include "analysis/sql_source.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

using namespace sql;

// --- Écriture sans WHERE ---------------------------------------------------------------------

/// Du texte ajouté après la valeur : une interpolation qui ne suit pas un opérateur.
bool hasAppendedText(const Words& words, std::size_t from, std::size_t end) {
    int depth = 0;
    for (std::size_t i = from; i < end; ++i) {
        const std::string& text = words[i].text;
        if (text == "(") ++depth;
        if (text == ")") --depth;
        if (depth != 0 || (text != "$$" && text != "{" && text != "%")) continue;
        const std::string& before = words[i - 1].text;
        if (before != "=" && before != "+" && before != "-") return true;
        // Interpolation d'une valeur : « {x} » ou « %s » se sautent en entier.
        if (text == "%") ++i;
        while (text == "{" && i + 1 < end && words[i].text != "}") ++i;
    }
    return false;
}

/// « nom = valeur » ou « t.nom = valeur », sans morceau ajouté.
bool isWholeAssignment(const Words& words, const Statement& part) {
    std::size_t at = part.begin;
    while (at + 2 < part.end && words[at + 1].text == ".") at += 2;
    return at + 2 < part.end && isName(words[at].text) && words[at + 1].text == "=" &&
           !hasAppendedText(words, at + 2, part.end);
}

bool restricts(const std::string& word) {
    return word == "where" || word == "from" || word == "join" || word == "limit";
}

/// « set a = x, b = y » jusqu'au bout, sans rien qui restreigne.
bool updatesEveryRow(const Words& words, std::size_t at, std::size_t end) {
    if (at < end && words[at].text == "as") ++at;
    if (at < end && words[at].text != "set") ++at;  // Alias.
    if (at >= end || words[at].text != "set") return false;
    int depth = 0;
    std::size_t begin = at + 1;
    for (std::size_t i = begin; i < end; ++i) {
        const std::string& text = words[i].text;
        if (text == "(") ++depth;
        if (text == ")") --depth;
        if (depth != 0) continue;
        if (restricts(text)) return false;
        if (text != ",") continue;
        if (!isWholeAssignment(words, {begin, i})) return false;
        begin = i + 1;
    }
    return isWholeAssignment(words, {begin, end});
}

/// Fonction dont le nom annonce qu'elle vide tout.
bool meansEverything(const FunctionInfo* function) {
    if (!function) return false;
    const std::string name = lowercase(function->name);
    return std::ranges::any_of(
        std::initializer_list<std::string_view>{"reset", "clear", "purge", "truncate", "wipe",
                                                "all", "migrat", "seed", "cleanup"},
        [&](std::string_view part) { return name.find(part) != std::string::npos; });
}

/// L'écriture de l'instruction, si elle touche toute une table qui n'est pas de passage.
std::optional<Write> unfiltered(const Words& words, const Statement& statement) {
    const auto write = writeOf(words, statement);
    if (!write || write->verb == "insert" || isScratchTable(write->table)) return std::nullopt;
    const bool everyRow = write->verb == "delete"
                              ? write->after == statement.end
                              : updatesEveryRow(words, write->after, statement.end);
    return everyRow ? write : std::nullopt;
}

void checkUnfiltered(const RuleContext& context, const Source& source, const Literal& literal) {
    for (const Statement& statement : statementsOf(literal.words)) {
        const auto write = unfiltered(literal.words, statement);
        if (!write || executionsOf(source, context.project(), literal).empty()) continue;
        const FunctionInfo* function = innermost(context.project(), source.path,
                                                 source.lexed.tokens[literal.token].offset);
        if (meansEverything(function)) continue;
        const std::string_view harm = write->verb == "delete"
                                          ? "DELETE sans WHERE : vide toute la table "
                                          : "UPDATE sans WHERE : modifie toute la table ";
        context.report({source.path, literal.line + literal.words[statement.begin].line - 1, 1},
                       std::string(harm) + write->table,
                       "Ajouter un WHERE, ou expliquer pourquoi toutes les lignes sont visées",
                       function ? function->id : std::string{});
    }
}

void unfilteredWriteRule(const RuleContext& context) {
    for (const FileInfo& file : context.project().files) {
        if (isSkipped(file.path) || !mayHoldSql(context.source(file.path))) continue;
        const Source source = readSource(context, file.path);
        for (const Literal& literal : literalsOf(source)) {
            checkUnfiltered(context, source, literal);
        }
    }
}

// --- Écritures liées sans transaction --------------------------------------------------------

/// Une requête d'écriture et l'appel qui l'exécute.
struct Writing {
    std::size_t call = 0;
    Write write;
    Words words;
};

/// Le texte parle de transaction : elle peut entourer les requêtes, ici ou chez l'appelant.
bool speaksOfTransaction(std::string_view text) {
    static const std::regex words(
        "transaction|commit|rollback|\\bbegin\\b|atomic|autocommit|unitofwork|savechanges|"
        "getconnection|\\b(tx|trx)\\b",
        std::regex::icase);
    return std::regex_search(text.begin(), text.end(), words);
}

/// Un appelant de la fonction parle de transaction dans son fichier.
bool callerMayOpen(const RuleContext& context, const FunctionInfo& function) {
    return std::ranges::any_of(context.project().functions, [&](const FunctionInfo& caller) {
        return std::ranges::find(caller.references, function.id) != caller.references.end() &&
               speaksOfTransaction(context.source(caller.location.file));
    });
}

/// Les mots de la première liste entre parenthèses de la fonction.
std::set<std::string_view> parametersOf(const Source& source, const FunctionInfo& function) {
    std::size_t i = 0;
    while (i < source.size() && source.lexed.tokens[i].offset < function.startOffset) ++i;
    while (i < source.size() && source.at(i) != "(" && source.at(i) != "=>") ++i;
    std::set<std::string_view> parameters;
    if (i >= source.size() || source.match[i] == kNone) return parameters;
    for (std::size_t j = i + 1; j < source.match[i]; ++j) parameters.insert(source.at(j));
    return parameters;
}

bool isConnectionName(std::string_view name) {
    const std::string lower = lowercase(std::string(name));
    return lower == "db" || lower.find("conn") != std::string::npos ||
           lower.find("client") != std::string::npos ||
           lower.find("session") != std::string::npos;
}

/// L'objet qui exécute, ou un argument, est reçu de l'appelant : « client.query(...) ».
bool receivesConnection(const Source& source, const FunctionInfo& function, std::size_t call) {
    const std::set<std::string_view> parameters = parametersOf(source, function);
    if (call >= 3 && source.at(call - 2) == "." && parameters.contains(source.at(call - 3))) {
        return true;
    }
    const std::size_t close = source.match[call];
    for (std::size_t i = call + 1; close != kNone && i < close; ++i) {
        if (isConnectionName(source.at(i)) && parameters.contains(source.at(i))) return true;
    }
    return false;
}

std::string singular(const std::string& table) {
    return table.size() > 3 && table.ends_with('s') ? table.substr(0, table.size() - 1) : table;
}

/// La requête cite la clé de l'autre table : « order_id » ou « id_order ».
bool citesKeyOf(const Words& words, const std::string& table) {
    const std::string one = singular(table);
    return std::ranges::any_of(words, [&](const SqlWord& word) {
        return word.text == one + "_id" || word.text == "id_" + one || word.text == one + "id";
    });
}

/// Deux écritures qui n'ont de sens qu'ensemble : un remplacement, ou des tables liées.
bool areLinked(const Writing& first, const Writing& second) {
    const std::string& a = first.write.table;
    const std::string& b = second.write.table;
    if (a == b) return first.write.verb == "delete" && second.write.verb == "insert";
    return b.starts_with(singular(a) + "_") || a.starts_with(singular(b) + "_") ||
           citesKeyOf(first.words, b) || citesKeyOf(second.words, a);
}

/// Entre les deux, rien qui les rende exclusives ou qui répare l'échec.
bool runTogether(const Source& source, std::size_t from, std::size_t to) {
    for (std::size_t i = from; i < to; ++i) {
        const std::string_view text = source.at(i);
        if (text == "else" || text == "elif" || text == "case" || text == "catch" ||
            text == "return" || text == "break" || text == "continue") {
            return false;
        }
    }
    return true;
}

void checkWrites(const RuleContext& context, const Source& source, const FunctionInfo& function,
                 std::vector<Writing>& writings) {
    std::ranges::sort(writings, {}, &Writing::call);
    for (std::size_t j = 1; j < writings.size(); ++j) {
        for (std::size_t i = 0; i < j; ++i) {
            if (writings[i].call == writings[j].call || !areLinked(writings[i], writings[j]) ||
                !runTogether(source, writings[i].call, writings[j].call)) {
                continue;
            }
            if (callerMayOpen(context, function)) return;
            context.report({source.path, source.lexed.tokens[writings[j].call].line, 1},
                           "Écritures liées dans " + writings[i].write.table + " et " +
                               writings[j].write.table +
                               " sans transaction : un échec entre les deux laisse la base à "
                               "moitié modifiée",
                           "Les exécuter dans une même transaction", function.id);
            return;
        }
    }
}

/// Les écritures exécutées, rangées par la fonction qui les écrit.
std::map<const FunctionInfo*, std::vector<Writing>> writingsOf(const RuleContext& context,
                                                               const Source& source) {
    std::map<const FunctionInfo*, std::vector<Writing>> functions;
    for (const Literal& literal : literalsOf(source)) {
        const auto write = writeOf(literal.words, {0, literal.words.size()});
        if (!write || isScratchTable(write->table)) continue;
        const FunctionInfo* function = innermost(context.project(), source.path,
                                                 source.lexed.tokens[literal.token].offset);
        if (!function) continue;
        for (const std::size_t call : executionsOf(source, context.project(), literal)) {
            if (receivesConnection(source, *function, call)) continue;
            functions[function].push_back({call, *write, literal.words});
        }
    }
    return functions;
}

void missingTransactionRule(const RuleContext& context) {
    for (const FileInfo& file : context.project().files) {
        // Python valide à la demande : l'absence de « commit » ne prouve rien.
        if (isSkipped(file.path) || file.path.ends_with(".py") ||
            !mayHoldSql(context.source(file.path))) {
            continue;
        }
        const Source source = readSource(context, file.path);
        if (speaksOfTransaction(source.text)) continue;
        for (auto& [function, writings] : writingsOf(context, source)) {
            checkWrites(context, source, *function, writings);
        }
    }
}

// --- Colonnes inconnues ----------------------------------------------------------------------

/// « insert into t (a, b) » ; rien si la liste n'est pas faite de noms seuls.
std::vector<std::string> insertedColumns(const Words& words, std::size_t at, std::size_t end) {
    std::vector<std::string> columns;
    if (at >= end || words[at].text != "(") return columns;
    for (++at; at + 1 < end && isName(words[at].text); at += 2) {
        columns.push_back(words[at].text);  // dragon-eyes-ignore: perf-missing-reserve
        if (words[at + 1].text == ")") return columns;
        if (words[at + 1].text != ",") break;
    }
    return {};
}

/// « update t set a = ... ». Avec « from » ou un alias, la cible n'est pas sûre : rien.
std::vector<std::string> assignedColumns(const Words& words, std::size_t at, std::size_t end) {
    std::vector<std::string> columns;
    if (at >= end || words[at].text != "set") return columns;
    int depth = 0;
    for (std::size_t i = at; i < end; ++i) {
        const std::string& text = words[i].text;
        if (text == "(") ++depth;
        if (text == ")") --depth;
        if (depth != 0) continue;
        if (text == "from" || text == "join") return {};
        if (text == "where") break;
        const bool assigns = (text == "set" || text == ",") && i + 2 < end;
        if (assigns && isName(words[i + 1].text) && words[i + 2].text == "=") {
            columns.push_back(words[i + 1].text);  // dragon-eyes-ignore: perf-missing-reserve
        }
    }
    return columns;
}

std::vector<std::string> writtenColumns(const Words& words, const Write& write, std::size_t end) {
    if (write.verb == "insert") return insertedColumns(words, write.after, end);
    if (write.verb == "update") return assignedColumns(words, write.after, end);
    return {};
}

/// Vrai si le code crée ou modifie lui-même la table : le schéma ne dit alors pas tout.
bool isShapedByCode(const std::vector<Literal>& literals, const std::string& table) {
    return std::ranges::any_of(literals, [&](const Literal& literal) {
        const Words& words = literal.words;
        const bool shapes = std::ranges::any_of(words, [](const SqlWord& word) {
            return word.text == "alter" || word.text == "create";
        });
        return shapes && std::ranges::find(words, table, &SqlWord::text) != words.end();
    });
}

void checkColumns(const RuleContext& context, const std::string& path, const Literal& literal,
                  const std::vector<Literal>& all) {
    const auto& schema = context.project().tableColumns;
    for (const Statement& statement : statementsOf(literal.words)) {
        const auto write = writeOf(literal.words, statement);
        if (!write) continue;
        const auto table = schema.find(write->table);
        if (table == schema.end() || table->second.contains("*")) continue;
        for (const std::string& column : writtenColumns(literal.words, *write, statement.end)) {
            if (table->second.contains(column) || isShapedByCode(all, write->table)) continue;
            context.report({path, literal.line + literal.words[statement.begin].line - 1, 1},
                           "Colonne " + column + " absente de la table " + write->table +
                               " telle que les fichiers .sql la créent",
                           "Corriger le nom, ou ajouter la colonne au schéma");
        }
    }
}

void unknownColumnRule(const RuleContext& context) {
    if (context.project().tableColumns.empty()) return;
    std::vector<std::pair<std::string, std::vector<Literal>>> files;
    std::vector<Literal> all;
    for (const FileInfo& file : context.project().files) {
        if (!mayHoldSql(context.source(file.path))) continue;
        std::vector<Literal> literals = literalsOf(readSource(context, file.path));
        std::ranges::copy(literals, std::back_inserter(all));
        if (!isSkipped(file.path)) files.emplace_back(file.path, std::move(literals));
    }
    for (const auto& [path, literals] : files) {
        for (const Literal& literal : literals) checkColumns(context, path, literal, all);
    }
}

}  // namespace

void addQueryRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules, {"bug-unfiltered-write", "UPDATE ou DELETE sans WHERE", Bug, Warning},
            unfilteredWriteRule);
    addRule(rules, {"perf-query-in-loop", "Requête exécutée dans une boucle", Performance, Info},
            sql::queryInLoopRule);
    addRule(rules, {"bug-missing-transaction", "Écritures liées sans transaction", Bug, Info},
            missingTransactionRule);
    addRule(rules, {"bug-unknown-column", "Colonne absente du schéma", Bug, Warning},
            unknownColumnRule);
}

}  // namespace dragon_eyes
