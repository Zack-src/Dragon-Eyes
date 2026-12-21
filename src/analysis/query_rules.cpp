// Défauts des requêtes selon la façon dont le code les exécute, quel que soit le langage. Seuls
// les textes écrits en entier sont jugés : au moindre doute, la règle se tait.
#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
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

// --- Requête en boucle -----------------------------------------------------------------------

/// Une boucle qui parcourt une collection : son corps, et les noms propres à chaque tour.
struct Loop {
    std::size_t begin = 0;
    std::size_t end = 0;  ///< Exclu.
    std::set<std::string> names;
};

/// Parcours par lots, reprises et pages : la requête y est répétée à dessein.
bool isBatching(const std::string& name) {
    const std::string lower = lowercase(name);
    return std::ranges::any_of(
        std::initializer_list<std::string_view>{"batch", "chunk", "page", "attempt", "retry",
                                                "retries", "+="},
        [&](std::string_view part) { return lower.find(part) != std::string::npos; });
}

/// Liste écrite sur place ou constante : le nombre de tours ne grandit pas avec les données.
bool isFixedCollection(std::string_view first) {
    const bool constant = first.size() > 1 && std::ranges::all_of(first, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return std::isupper(byte) != 0 || std::isdigit(byte) != 0 || c == '_';
    });
    return constant || first == "[" || first == "{";
}

/// « for (x of xs) », « foreach ($xs as $x) », « for _, x := range xs »... Les noms précèdent
/// le séparateur, sauf en PHP. Une boucle sans séparateur ni compteur (« while ») n'est pas lue.
std::optional<Loop> readHeader(const Source& source, std::size_t begin, std::size_t end) {
    Loop loop;
    std::size_t separator = kNone;
    for (std::size_t i = begin; i < end; ++i) {
        const std::string_view text = source.at(i);
        if (isBatching(std::string(text))) return std::nullopt;
        const bool splits = text == "of" || text == "in" || text == ":" || text == "as" ||
                            text == ":=" || text == "=";
        if (separator == kNone && splits) separator = i;
    }
    if (separator == kNone) return std::nullopt;
    const std::string_view kind = source.at(separator);
    std::size_t collection = separator + 1;
    if (source.at(collection) == "range") ++collection;
    if (kind != "as" && kind != "=" && isFixedCollection(source.at(collection))) {
        return std::nullopt;
    }
    for (std::size_t i = kind == "as" ? separator + 1 : begin;
         i < (kind == "as" ? end : separator); ++i) {
        const Token& token = source.lexed.tokens[i];
        if (token.kind == TokenKind::Identifier && token.text != "_") {
            loop.names.emplace(token.text);
        }
    }
    return loop.names.empty() ? std::nullopt : std::optional(loop);
}

/// « for x in xs: » : le corps est plus en retrait que le « for ».
std::optional<Loop> pythonLoop(const Source& source, std::size_t at) {
    const auto indentOf = [&](std::size_t i) {
        const std::size_t offset = source.lexed.tokens[i].offset;
        std::size_t start = source.text.rfind('\n', offset);
        start = start == std::string_view::npos ? 0 : start + 1;
        return source.text.find_first_not_of(" \t", start) - start;
    };
    const std::size_t offset = source.lexed.tokens[at].offset;
    const std::size_t indent = indentOf(at);
    // Un « for » en milieu de ligne est celui d'une compréhension.
    if (offset < indent || (offset != indent && source.text[offset - indent - 1] != '\n')) {
        return std::nullopt;
    }
    std::size_t colon = at + 1;
    while (colon < source.size() && source.at(colon) != ":") {
        if (source.match[colon] != kNone && source.match[colon] > colon) colon = source.match[colon];
        ++colon;
    }
    auto loop = readHeader(source, at + 1, colon);
    if (!loop) return loop;
    loop->begin = colon + 1;
    loop->end = loop->begin;
    while (loop->end < source.size() && indentOf(loop->end) > indent) ++loop->end;
    return loop;
}

/// « for (...) { ... } », avec ou sans parenthèses ni accolades.
std::optional<Loop> bracedLoop(const Source& source, std::size_t at) {
    std::size_t begin = at + 1;
    std::size_t end = begin;
    std::size_t body = 0;
    if (source.at(begin) == "await") ++begin;
    if (source.at(begin) == "(") {
        if (source.match[begin] == kNone) return std::nullopt;
        end = source.match[begin];
        body = end + 1;
        ++begin;
    } else {
        for (end = begin; end < source.size() && source.at(end) != "{"; ++end) {
            if (source.at(end) == ";") return std::nullopt;
        }
        body = end;
    }
    auto loop = readHeader(source, begin, end);
    if (!loop) return loop;
    loop->begin = body;
    if (source.at(body) == "{" && source.match[body] != kNone) {
        loop->end = source.match[body];
    } else {
        loop->end = body;
        while (loop->end < source.size() && source.at(loop->end) != ";") ++loop->end;
    }
    return loop;
}

/// « xs.forEach(x => ...) » et « xs.map(...) ».
std::optional<Loop> callbackLoop(const Source& source, std::size_t at) {
    if (at < 2 || source.at(at - 1) != "." || source.at(at + 1) != "(" ||
        source.match[at + 1] == kNone || isFixedCollection(source.at(at - 2))) {
        return std::nullopt;
    }
    // Une liste écrite sur place : « ["a", "b"].forEach ».
    if (source.at(at - 2) == "]" && source.match[at - 2] != kNone) {
        const std::string_view before = source.at(previous(source, source.match[at - 2]));
        if (before == "=" || before == "(" || before == ";" || before == "of") return std::nullopt;
    }
    Loop loop{at + 2, source.match[at + 1], {}};
    std::size_t arrow = loop.begin;
    while (arrow < loop.end && source.at(arrow) != "=>") ++arrow;
    if (arrow >= loop.end) return std::nullopt;
    for (std::size_t i = loop.begin; i < arrow; ++i) {
        const Token& token = source.lexed.tokens[i];
        if (isBatching(std::string(token.text))) return std::nullopt;
        if (token.kind == TokenKind::Identifier && token.text != "_") {
            loop.names.emplace(token.text);
        }
    }
    return loop.names.empty() ? std::nullopt : std::optional(loop);
}

/// Les mots d'une interpolation ou d'un texte citant l'un des noms.
bool cites(std::string_view text, const std::string& name) {
    for (const std::string_view opening : {"{", "$"}) {
        const std::string part = std::string(opening) + name;
        for (auto at = text.find(part); at != std::string_view::npos;
             at = text.find(part, at + 1)) {
            const std::size_t after = at + part.size();
            if (after >= text.size() ||
                (std::isalnum(static_cast<unsigned char>(text[after])) == 0 &&
                 text[after] != '_')) {
                return true;
            }
        }
    }
    return false;
}

bool mentionsAny(const Source& source, std::size_t begin, std::size_t end,
                 const std::set<std::string>& names) {
    for (std::size_t i = begin; i < end; ++i) {
        const Token& token = source.lexed.tokens[i];
        if (token.kind == TokenKind::String) {
            if (std::ranges::any_of(names, [&](const auto& n) { return cites(token.text, n); })) {
                return true;
            }
        } else if (names.contains(std::string(token.text))) {
            return true;
        }
    }
    return false;
}

std::vector<Loop> loopsOf(const Source& source) {
    const bool python = source.path.ends_with(".py");
    std::vector<Loop> loops;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const std::string_view text = source.at(i);
        std::optional<Loop> loop;
        if (text == "for" || text == "foreach") {
            loop = python ? pythonLoop(source, i) : bracedLoop(source, i);
        } else if (text == "forEach" || text == "map" || text == "flatMap") {
            loop = callbackLoop(source, i);
        }
        if (!loop) continue;
        // Ce que le corps tire d'un nom propre au tour l'est aussi : « id = row.id ».
        for (std::size_t j = loop->begin + 1; j + 1 < loop->end; ++j) {
            if (source.at(j) != "=" && source.at(j) != ":=") continue;
            std::size_t stop = j + 1;
            while (stop < loop->end && source.at(stop) != ";" &&
                   source.lexed.tokens[stop].line == source.lexed.tokens[j].line) {
                ++stop;
            }
            if (mentionsAny(source, j + 1, stop, loop->names)) {
                loop->names.emplace(source.at(j - 1));
            }
        }
        loops.push_back(std::move(*loop));
    }
    return loops;
}

/// Une lecture d'une table, sans verrou posé exprès.
bool isLookup(const Words& words) {
    const std::string& verb = words.front().text;
    if (verb != "select" && verb != "with") return false;
    bool reads = false;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string& text = words[i].text;
        if (text == "from") reads = true;
        if (text == "updlock" || text == "insert" || text == "delete" ||
            (text == "update" && i > 0)) {
            return false;
        }
    }
    return reads;
}

void queryInLoopRule(const RuleContext& context) {
    for (const FileInfo& file : context.project().files) {
        if (isSkipped(file.path)) continue;
        const Source source = readSource(context, file.path);
        const std::vector<Literal> literals = literalsOf(source);
        if (literals.empty()) continue;
        const std::vector<Loop> loops = loopsOf(source);
        std::set<std::size_t> reported;
        for (const Literal& literal : literals) {
            if (!isLookup(literal.words)) continue;
            for (const std::size_t call : executionsOf(source, context.project(), literal)) {
                const std::size_t close = source.match[call];
                if (close == kNone) continue;
                const bool perItem = std::ranges::any_of(loops, [&](const Loop& loop) {
                    return call >= loop.begin && call < loop.end &&
                           mentionsAny(source, call, close, loop.names);
                });
                if (!perItem || !reported.insert(call).second) continue;
                const FunctionInfo* function = innermost(context.project(), file.path,
                                                         source.lexed.tokens[call].offset);
                context.report({file.path, source.lexed.tokens[call].line, 1},
                               "Requête exécutée à chaque tour de boucle : autant d'allers-retours "
                               "vers la base que d'éléments",
                               "Charger tous les éléments en une requête (IN, jointure), puis les "
                               "répartir",
                               function ? function->id : std::string{});
            }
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

/// L'objet qui exécute, ou un argument, est reçu de l'appelant : « client.query(...) ».
bool receivesConnection(const Source& source, const FunctionInfo& function, std::size_t call) {
    std::set<std::string_view> parameters;
    std::size_t i = 0;
    while (i < source.size() && source.lexed.tokens[i].offset < function.startOffset) ++i;
    while (i < source.size() && source.at(i) != "(" && source.at(i) != "=>") ++i;
    if (i < source.size() && source.match[i] != kNone) {
        for (std::size_t j = i + 1; j < source.match[i]; ++j) parameters.insert(source.at(j));
    }
    if (call >= 3 && source.at(call - 2) == "." && parameters.contains(source.at(call - 3))) {
        return true;
    }
    const std::size_t close = source.match[call];
    for (std::size_t j = call + 1; close != kNone && j < close; ++j) {
        const std::string name = lowercase(std::string(source.at(j)));
        const bool connection = name.find("conn") != std::string::npos ||
                                name.find("client") != std::string::npos ||
                                name.find("session") != std::string::npos || name == "db";
        if (connection && parameters.contains(source.at(j))) return true;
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

void missingTransactionRule(const RuleContext& context) {
    for (const FileInfo& file : context.project().files) {
        // Python valide à la demande : l'absence de « commit » ne prouve rien.
        if (isSkipped(file.path) || file.path.ends_with(".py")) continue;
        const Source source = readSource(context, file.path);
        if (speaksOfTransaction(source.text)) continue;
        std::map<const FunctionInfo*, std::vector<Writing>> functions;
        for (const Literal& literal : literalsOf(source)) {
            const auto write = writeOf(literal.words, {0, literal.words.size()});
            if (!write || isScratchTable(write->table)) continue;
            const FunctionInfo* function = innermost(context.project(), file.path,
                                                     source.lexed.tokens[literal.token].offset);
            if (!function) continue;
            for (const std::size_t call : executionsOf(source, context.project(), literal)) {
                if (receivesConnection(source, *function, call)) continue;
                functions[function].push_back({call, *write, literal.words});
            }
        }
        for (auto& [function, writings] : functions) {
            checkWrites(context, source, *function, writings);
        }
    }
}

// --- Colonnes inconnues ----------------------------------------------------------------------

/// Colonnes qu'une requête écrit : « insert into t (a, b) » ou « update t set a = ... ».
std::vector<std::string> writtenColumns(const Words& words, const Write& write, std::size_t end) {
    std::vector<std::string> columns;
    std::size_t at = write.after;
    if (write.verb == "insert") {
        if (at >= end || words[at].text != "(") return {};
        for (++at; at + 1 < end && isName(words[at].text); at += 2) {
            columns.push_back(words[at].text);  // dragon-eyes-ignore: perf-missing-reserve
            if (words[at + 1].text == ")") return columns;
            if (words[at + 1].text != ",") break;
        }
        return {};
    }
    // Avec « from » ou un alias, la cible n'est pas sûre.
    if (write.verb != "update" || at >= end || words[at].text != "set") return {};
    int depth = 0;
    for (std::size_t i = at; i < end; ++i) {
        const std::string& text = words[i].text;
        if (text == "(") ++depth;
        if (text == ")") --depth;
        if (depth != 0) continue;
        if (text == "from" || text == "join") return {};
        if (text == "where") break;
        if ((text == "set" || text == ",") && i + 2 < end && isName(words[i + 1].text) &&
            words[i + 2].text == "=") {
            columns.push_back(words[i + 1].text);
        }
    }
    return columns;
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

void unknownColumnRule(const RuleContext& context) {
    const auto& schema = context.project().tableColumns;
    if (schema.empty()) return;
    std::vector<std::pair<std::string, std::vector<Literal>>> files;
    std::vector<Literal> all;
    for (const FileInfo& file : context.project().files) {
        std::vector<Literal> literals = literalsOf(readSource(context, file.path));
        std::ranges::copy(literals, std::back_inserter(all));
        if (!isSkipped(file.path)) files.emplace_back(file.path, std::move(literals));
    }
    for (const auto& [path, literals] : files) {
        for (const Literal& literal : literals) {
            for (const Statement& statement : statementsOf(literal.words)) {
                const auto write = writeOf(literal.words, statement);
                if (!write) continue;
                const auto table = schema.find(write->table);
                if (table == schema.end() || table->second.contains("*")) continue;
                for (const std::string& column :
                     writtenColumns(literal.words, *write, statement.end)) {
                    if (table->second.contains(column) || isShapedByCode(all, write->table)) {
                        continue;
                    }
                    context.report(
                        {path, literal.line + literal.words[statement.begin].line - 1, 1},
                        "Colonne " + column + " absente de la table " + write->table +
                            " telle que les fichiers .sql la créent",
                        "Corriger le nom, ou ajouter la colonne au schéma");
                }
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
    addRule(rules, {"perf-query-in-loop", "Requête exécutée dans une boucle", Performance, Info},
            queryInLoopRule);
    addRule(rules, {"bug-missing-transaction", "Écritures liées sans transaction", Bug, Info},
            missingTransactionRule);
    addRule(rules, {"bug-unknown-column", "Colonne absente du schéma", Bug, Warning},
            unknownColumnRule);
}

}  // namespace dragon_eyes
