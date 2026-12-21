// Une même lecture répétée pour chaque élément d'une collection (« N+1 »).
#include <algorithm>
#include <cctype>
#include <regex>
#include <set>

#include "analysis/sql_source.hpp"
#include "util/files.hpp"

namespace dragon_eyes::sql {

namespace {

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

/// Le mot qui sépare les noms de la collection ; `kNone` s'il n'y en a pas, ou pour des lots.
std::size_t separatorOf(const Source& source, std::size_t begin, std::size_t end) {
    static const std::set<std::string_view> separators{"of", "in", ":", "as", ":=", "="};
    std::size_t separator = kNone;
    for (std::size_t i = begin; i < end; ++i) {
        const std::string_view text = source.at(i);
        if (isBatching(std::string(text))) return kNone;
        if (separator == kNone && separators.contains(text)) separator = i;
    }
    return separator;
}

std::set<std::string> namesIn(const Source& source, std::size_t begin, std::size_t end) {
    std::set<std::string> names;
    for (std::size_t i = begin; i < end; ++i) {
        const Token& token = source.lexed.tokens[i];
        if (token.kind == TokenKind::Identifier && token.text != "_") names.emplace(token.text);
    }
    return names;
}

/// « for (x of xs) », « foreach ($xs as $x) », « for _, x := range xs »... Les noms précèdent
/// le séparateur, sauf en PHP. Une boucle sans séparateur ni compteur (« while ») n'est pas lue.
std::optional<Loop> readHeader(const Source& source, std::size_t begin, std::size_t end) {
    const std::size_t separator = separatorOf(source, begin, end);
    if (separator == kNone) return std::nullopt;
    const std::string_view kind = source.at(separator);
    std::size_t collection = separator + 1;
    if (source.at(collection) == "range") ++collection;
    if (kind != "as" && kind != "=" && isFixedCollection(source.at(collection))) {
        return std::nullopt;
    }
    Loop loop;
    loop.names = kind == "as" ? namesIn(source, separator + 1, end)
                              : namesIn(source, begin, separator);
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

/// Une liste écrite sur place : « ["a", "b"].forEach ».
bool isWrittenList(const Source& source, std::size_t last) {
    if (source.at(last) != "]" || source.match[last] == kNone) return false;
    const std::string_view before = source.at(previous(source, source.match[last]));
    return before == "=" || before == "(" || before == ";" || before == "of";
}

/// « xs.forEach(x => ...) » et « xs.map(...) ».
std::optional<Loop> callbackLoop(const Source& source, std::size_t at) {
    if (at < 2 || source.at(at - 1) != "." || source.at(at + 1) != "(" ||
        source.match[at + 1] == kNone || isFixedCollection(source.at(at - 2)) ||
        isWrittenList(source, at - 2)) {
        return std::nullopt;
    }
    Loop loop{at + 2, source.match[at + 1], {}};
    std::size_t arrow = loop.begin;
    while (arrow < loop.end && source.at(arrow) != "=>") {
        if (isBatching(std::string(source.at(arrow++)))) return std::nullopt;
    }
    if (arrow >= loop.end) return std::nullopt;
    loop.names = namesIn(source, loop.begin, arrow);
    return loop.names.empty() ? std::nullopt : std::optional(loop);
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

/// Ce que le corps tire d'un nom propre au tour l'est aussi : « id = row.id ».
void spreadNames(const Source& source, Loop& loop) {
    for (std::size_t i = loop.begin + 1; i + 1 < loop.end; ++i) {
        if (source.at(i) != "=" && source.at(i) != ":=") continue;
        std::size_t stop = i + 1;
        while (stop < loop.end && source.at(stop) != ";" &&
               source.lexed.tokens[stop].line == source.lexed.tokens[i].line) {
            ++stop;
        }
        if (mentionsAny(source, i + 1, stop, loop.names)) loop.names.emplace(source.at(i - 1));
    }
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
        spreadNames(source, *loop);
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

/// La table lue porte un nom calculé à l'exécution : les requêtes ne peuvent pas être réunies.
/// Une constante en majuscules et un préfixe de base (« ${db}.t ») ne comptent pas.
bool readsComputedTable(std::string_view text) {
    static const std::regex computed(
        R"((?:FROM|From|from|JOIN|Join|join)\s*\(?\s*\[?(?:\$?\{(?![A-Z0-9_]+\})[^}]*\}(?!\]?\.)|%))");
    return std::regex_search(text.begin(), text.end(), computed);
}

/// L'appel est dans une boucle, et ce qu'il reçoit change à chaque tour.
bool runsPerItem(const Source& source, const std::vector<Loop>& loops, std::size_t call) {
    const std::size_t close = source.match[call];
    return close != kNone && std::ranges::any_of(loops, [&](const Loop& loop) {
               return call >= loop.begin && call < loop.end &&
                      mentionsAny(source, call, close, loop.names);
           });
}

void reportLookup(const RuleContext& context, const Source& source, std::size_t call) {
    const Token& token = source.lexed.tokens[call];
    const FunctionInfo* function = innermost(context.project(), source.path, token.offset);
    context.report({source.path, token.line, 1},
                   "Requête exécutée à chaque tour de boucle : autant d'allers-retours vers la "
                   "base que d'éléments",
                   "Charger tous les éléments en une requête (IN, jointure), puis les répartir",
                   function ? function->id : std::string{});
}

void checkLookups(const RuleContext& context, const Source& source,
                  const std::vector<Literal>& literals) {
    const std::vector<Loop> loops = loopsOf(source);
    std::set<std::size_t> reported;
    for (const Literal& literal : literals) {
        if (!isLookup(literal.words) || readsComputedTable(source.at(literal.token))) continue;
        for (const std::size_t call : executionsOf(source, context.project(), literal)) {
            if (runsPerItem(source, loops, call) && reported.insert(call).second) {
                reportLookup(context, source, call);
            }
        }
    }
}

}  // namespace

void queryInLoopRule(const RuleContext& context) {
    for (const FileInfo& file : context.project().files) {
        if (isSkipped(file.path) || !mayHoldSql(context.source(file.path))) continue;
        const Source source = readSource(context, file.path);
        const std::vector<Literal> literals = literalsOf(source);
        if (!literals.empty()) checkLookups(context, source, literals);
    }
}

}  // namespace dragon_eyes::sql
