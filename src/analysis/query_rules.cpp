// Défauts des requêtes selon la façon dont le code les exécute, quel que soit le langage. Seuls
// les textes écrits en entier sont jugés : au moindre doute, la règle se tait.
#include <algorithm>
#include <cctype>
#include <optional>
#include <set>

#include "analysis/rules.hpp"
#include "util/files.hpp"
#include "util/sql.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

using Words = std::vector<SqlWord>;

constexpr std::size_t kNone = static_cast<std::size_t>(-1);

// --- Lecture d'un fichier --------------------------------------------------------------------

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

Source readSource(const RuleContext& context, const std::string& path) {
    Source source{path, context.source(path), {}, {}};
    source.lexed = lexFile(path, source.text);
    source.match.assign(source.size(), kNone);
    std::vector<std::size_t> open;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const std::string_view text = source.at(i);
        if (text == "(" || text == "{" || text == "[") {
            open.push_back(i);
        } else if ((text == ")" || text == "}" || text == "]") && !open.empty()) {
            source.match[open.back()] = i;
            source.match[i] = open.back();
            open.pop_back();
        }
    }
    return source;
}

/// Le contenu d'un texte, sans préfixe (f, r, N, @) ni guillemets.
std::string_view contentOf(std::string_view token) {
    const std::size_t first = token.find_first_of("\"'`");
    if (first == std::string_view::npos) return {};
    const char quote = token[first];
    std::size_t begin = first;
    std::size_t end = token.size();
    while (begin < end && token[begin] == quote) ++begin;
    while (end > begin && token[end - 1] == quote) --end;
    return token.substr(begin, end - begin);
}

/// Les mots d'une requête : une interpolation « ${...} » devient « $$ ».
Words sqlWords(std::string_view text) {
    std::string flat;
    flat.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.substr(i, 2) != "${") {
            flat += text[i];
            continue;
        }
        flat += " $$ ";
        int depth = 0;
        for (++i; i < text.size(); ++i) {
            if (text[i] == '{') ++depth;
            if (text[i] == '}' && --depth == 0) break;
            if (text[i] == '\n') flat += '\n';
        }
    }
    Words words = splitSql(flat);
    joinBrackets(words);
    return words;
}

bool isName(const std::string& word) {
    const auto first = static_cast<unsigned char>(word.empty() ? ' ' : word.front());
    return std::isalpha(first) != 0 || first == '_' || first >= 0x80;
}

/// Une requête écrite d'un seul tenant dans le code.
struct Literal {
    std::size_t token = 0;
    unsigned line = 0;
    Words words;
};

bool glues(std::string_view text) {
    return text == "+" || text == "+=" || text == "." || text == ".=" || text == "<<" ||
           text == "%";
}

/// Morceau d'un texte assemblé : la suite de la requête est ailleurs.
bool isAssembled(const Source& source, std::size_t i) {
    const auto isString = [&](std::size_t at) {
        return at < source.size() && source.lexed.tokens[at].kind == TokenKind::String;
    };
    return glues(source.at(i - 1)) || glues(source.at(i + 1)) || isString(i + 1) ||
           (i > 0 && isString(i - 1));
}

std::vector<Literal> literalsOf(const Source& source) {
    static const std::set<std::string> openers{"select", "insert", "update",  "delete", "with",
                                               "begin",  "if",     "declare", "set",    "exec"};
    std::vector<Literal> literals;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const Token& token = source.lexed.tokens[i];
        if (token.kind != TokenKind::String) continue;
        Words words = sqlWords(contentOf(token.text));
        if (words.size() < 3 || !openers.contains(words.front().text)) continue;
        literals.push_back({i, token.line, std::move(words)});
    }
    return literals;
}

// --- Exécution d'une requête -----------------------------------------------------------------

/// La fonction la plus proche qui entoure la position.
const FunctionInfo* innermost(const Project& project, const std::string& file, std::size_t offset) {
    const FunctionInfo* found = nullptr;
    for (const FunctionInfo& function : project.functions) {
        if (function.location.file != file || offset < function.startOffset ||
            offset >= function.endOffset) {
            continue;
        }
        if (!found || function.startOffset > found->startOffset) found = &function;
    }
    return found;
}

/// Ce qui précède, sans compter le « $ » des variables PHP.
std::size_t previous(const Source& source, std::size_t i) {
    if (i == 0 || i == kNone) return kNone;
    return source.at(i - 1) == "$" ? previous(source, i - 1) : i - 1;
}

bool isWholeArgument(const Source& source, std::size_t i) {
    const std::string_view before = source.at(previous(source, i));
    const std::string_view after = source.at(i + 1);
    return (before == "(" || before == ",") && (after == ")" || after == ",");
}

/// La parenthèse de l'appel dont `i` est un argument, si cet appel exécute une requête.
std::size_t executingCall(const Source& source, std::size_t i) {
    static const std::set<std::string> runners{
        "query",        "queryrow",       "queryasync",     "querycontext",    "queryrowcontext",
        "execute",      "executequery",   "executeupdate",  "executenonquery", "executereader",
        "executescalar", "executeasync",  "executesql",     "exec",            "execasync",
        "execcontext",  "run",            "prepare",        "raw",             "fetch",
        "fetchrow",     "fetchone",       "fetchall",       "get",             "all",
        "mysql_query",  "mysqli_query",   "pg_query",       "sqlite3_exec",    "sqlexecdirect",
        "sqlprepare",   "sqlite3_prepare_v2", "sqlcommand"};
    if (!isWholeArgument(source, i)) return kNone;
    std::size_t open = previous(source, i);
    while (open != kNone && source.at(open) != "(") {
        const std::string_view text = source.at(open);
        if (text == ")" || text == "}" || text == "]") open = source.match[open];
        open = open == kNone || open == 0 ? kNone : open - 1;
    }
    if (open == kNone || open == 0) return kNone;
    std::size_t name = open - 1;
    if (source.at(name) == ">") {  // « query<T>( »
        while (name > 0 && source.at(name) != "<") --name;
        if (name > 0) --name;
    }
    return runners.contains(lowercase(std::string(source.at(name)))) ? open : kNone;
}

/// Les appels qui exécutent le texte tel quel : sur place, ou par la variable qui le reçoit.
/// Vide si le texte est retouché, ou s'il part ailleurs.
std::vector<std::size_t> executionsOf(const Source& source, const Project& project,
                                      const Literal& literal) {
    const std::size_t i = literal.token;
    if (isAssembled(source, i)) return {};
    if (const std::size_t call = executingCall(source, i); call != kNone) return {call};

    std::size_t equal = previous(source, i);
    if (source.at(equal) != "=" && source.at(equal) != ":=") return {};
    std::size_t target = previous(source, equal);
    if (target != kNone && source.at(previous(source, target)) == ":") {  // « q: string = »
        target = previous(source, previous(source, target));
    }
    if (target == kNone) return {};
    const std::string name(source.at(target));
    const FunctionInfo* function =
        innermost(project, source.path, source.lexed.tokens[i].offset);
    const std::size_t end = function ? function->endOffset : source.text.size();

    std::vector<std::size_t> calls;
    for (std::size_t at = i + 1; at < source.size() && source.lexed.tokens[at].offset < end; ++at) {
        const Token& token = source.lexed.tokens[at];
        if (token.kind == TokenKind::String) {
            if (token.text.find("{" + name) != std::string_view::npos ||
                token.text.find("$" + name) != std::string_view::npos) {
                return {};
            }
            continue;
        }
        if (token.text != name) continue;
        const std::string_view next = source.at(at + 1);
        if (next == "=" || next == ":=") break;  // Un autre texte prend le nom.
        const std::size_t call = executingCall(source, at);
        if (call == kNone) return {};
        calls.push_back(call);
    }
    return calls;
}

// --- Instructions ----------------------------------------------------------------------------

struct Statement {
    std::size_t begin = 0;
    std::size_t end = 0;  ///< Le « ; » qui la termine, ou la fin du texte.
};

/// Les instructions d'un texte : au début, après « ; » ou après « begin ».
std::vector<Statement> statementsOf(const Words& words) {
    std::vector<Statement> statements;
    int depth = 0;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= words.size(); ++i) {
        const std::string_view text = i < words.size() ? std::string_view(words[i].text) : ";";
        if (text == "(") ++depth;
        if (text == ")") --depth;
        const bool opens = text == "begin" || text == "transaction" || text == "tran";
        if (depth != 0 || (text != ";" && !opens)) continue;
        if (i > begin) statements.push_back({begin, i});
        begin = i + 1;
    }
    return statements;
}

/// Une écriture et la table qu'elle vise.
struct Write {
    std::string verb;
    std::string table;
    std::size_t after = 0;  ///< Le mot qui suit la table.
};

/// « [from|into] a.b.t ». Vide pour une table temporaire, une variable ou un nom calculé.
std::optional<Write> writeOf(const Words& words, const Statement& statement) {
    const std::string& verb = words[statement.begin].text;
    std::size_t at = statement.begin + 1;
    if (verb == "delete" || verb == "insert") {
        const std::string_view link = verb == "delete" ? "from" : "into";
        if (at >= statement.end || words[at].text != link) return std::nullopt;
        ++at;
    } else if (verb != "update") {
        return std::nullopt;
    }
    bool temporary = false;
    while (at + 2 < statement.end && words[at + 1].text == ".") {
        temporary = temporary || words[at].text == "tempdb";
        at += 2;
    }
    if (temporary || at >= statement.end || !isName(words[at].text)) return std::nullopt;
    return Write{verb, words[at].text, at + 1};
}

// --- Écriture sans WHERE ---------------------------------------------------------------------

/// « set a = x, b = y » jusqu'au bout, sans rien qui restreigne ni morceau ajouté.
bool updatesEveryRow(const Words& words, std::size_t at, std::size_t end) {
    if (at < end && words[at].text == "as") ++at;
    if (at < end && words[at].text != "set") ++at;  // Alias.
    if (at >= end || words[at].text != "set") return false;
    int depth = 0;
    bool assigned = false;  // Vrai après « nom = ».
    for (std::size_t i = at + 1; i < end; ++i) {
        const std::string& text = words[i].text;
        if (text == "(") ++depth;
        if (text == ")") --depth;
        if (depth != 0) continue;
        if (text == "where" || text == "from" || text == "join" || text == "limit") return false;
        if (text == ",") {
            assigned = false;
        } else if (!assigned) {
            if (text == ".") continue;
            if (!isName(text)) return false;
            if (i + 1 < end && words[i + 1].text == "=") {
                assigned = true;
                ++i;
            }
        } else if (text == "$$" || text == "{" || text == "%") {
            const std::string& before = words[i - 1].text;
            if (before != "=" && before != "+" && before != "-") return false;
            // Interpolation d'une valeur : rien ne doit la suivre hors de ses accolades.
            if (text == "{") {
                while (i + 1 < end && words[i].text != "}") ++i;
            } else if (text == "%") {
                ++i;
            }
        }
    }
    return assigned;
}

/// Tables de passage, vidées à dessein.
bool isScratchTable(const std::string& table) {
    return std::ranges::any_of(std::initializer_list<std::string_view>{"tmp", "temp", "staging",
                                                                       "cache"},
                               [&](std::string_view part) {
                                   return table.find(part) != std::string::npos;
                               });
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

bool isSkipped(const std::string& path) {
    const std::string lower = lowercase(path);
    return isAuxiliary(path) || lower.find("migration") != std::string::npos ||
           lower.find("seed") != std::string::npos;
}

void unfilteredWriteRule(const RuleContext& context) {
    for (const FileInfo& file : context.project().files) {
        if (isSkipped(file.path)) continue;
        const Source source = readSource(context, file.path);
        for (const Literal& literal : literalsOf(source)) {
            for (const Statement& statement : statementsOf(literal.words)) {
                const auto write = writeOf(literal.words, statement);
                if (!write || write->verb == "insert" || isScratchTable(write->table)) continue;
                const bool everyRow =
                    write->verb == "delete"
                        ? write->after == statement.end
                        : updatesEveryRow(literal.words, write->after, statement.end);
                if (!everyRow || executionsOf(source, context.project(), literal).empty()) continue;
                const FunctionInfo* function = innermost(
                    context.project(), file.path, source.lexed.tokens[literal.token].offset);
                if (meansEverything(function)) continue;
                const unsigned line = literal.line + literal.words[statement.begin].line - 1;
                context.report({file.path, line, 1},
                               (write->verb == "delete" ? "DELETE sans WHERE : toute la table "
                                                        : "UPDATE sans WHERE : toute la table ") +
                                   write->table + " est " +
                                   (write->verb == "delete" ? "vidée" : "modifiée"),
                               "Ajouter un WHERE, ou expliquer pourquoi toutes les lignes sont "
                               "visées",
                               function ? function->id : std::string{});
            }
        }
    }
}

}  // namespace

void addQueryRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules, {"bug-unfiltered-write", "UPDATE ou DELETE sans WHERE", Bug, Warning},
            unfilteredWriteRule);
}

}  // namespace dragon_eyes
