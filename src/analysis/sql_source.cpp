#include "analysis/sql_source.hpp"

#include <algorithm>
#include <cctype>
#include <set>

#include "analysis/rules.hpp"
#include "util/files.hpp"

namespace dragon_eyes::sql {

namespace {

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

}  // namespace

bool mayHoldSql(std::string_view text) {
    const std::string lower = lowercase(std::string(text));
    return std::ranges::any_of(
        std::initializer_list<std::string_view>{"select", "insert", "update", "delete"},
        [&](std::string_view verb) { return lower.find(verb) != std::string::npos; });
}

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

bool isName(const std::string& word) {
    const auto first = static_cast<unsigned char>(word.empty() ? ' ' : word.front());
    return std::isalpha(first) != 0 || first == '_' || first >= 0x80;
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

const FunctionInfo* innermost(const Project& project, const std::string& file, std::size_t offset) {
    const FunctionInfo* found = nullptr;
    for (const FunctionInfo& function : project.functions) {
        const bool around = function.location.file == file && function.startOffset <= offset &&
                            offset < function.endOffset;
        if (around && (!found || function.startOffset > found->startOffset)) found = &function;
    }
    return found;
}

std::size_t previous(const Source& source, std::size_t i) {
    if (i == 0 || i == kNone) return kNone;
    return source.at(i - 1) == "$" ? previous(source, i - 1) : i - 1;
}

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

namespace {

bool isWholeArgument(const Source& source, std::size_t i) {
    const std::string_view before = source.at(previous(source, i));
    const std::string_view after = source.at(i + 1);
    return (before == "(" || before == ",") && (after == ")" || after == ",");
}

/// La parenthèse ouvrante de la liste d'arguments qui contient `i`.
std::size_t openingOf(const Source& source, std::size_t i) {
    std::size_t open = previous(source, i);
    while (open != kNone && source.at(open) != "(") {
        const std::string_view text = source.at(open);
        if (text == ")" || text == "}" || text == "]") open = source.match[open];
        open = open == kNone || open == 0 ? kNone : open - 1;
    }
    return open;
}

bool isRunner(std::string_view name) {
    static const std::set<std::string> runners{
        "query",         "queryrow",     "queryasync",    "querycontext",  "queryrowcontext",
        "execute",       "executequery", "executeupdate", "executereader", "executenonquery",
        "executescalar", "executeasync", "executesql",    "exec",          "execasync",
        "execcontext",   "run",          "prepare",       "raw",           "fetch",
        "fetchrow",      "fetchone",     "fetchall",      "get",           "all",
        "mysql_query",   "mysqli_query", "pg_query",      "sqlite3_exec",  "sqlite3_prepare_v2",
        "sqlexecdirect", "sqlprepare",   "sqlcommand"};
    return runners.contains(lowercase(std::string(name)));
}

/// La parenthèse de l'appel dont `i` est un argument, si cet appel exécute une requête.
std::size_t executingCall(const Source& source, std::size_t i) {
    if (!isWholeArgument(source, i)) return kNone;
    const std::size_t open = openingOf(source, i);
    if (open == kNone || open == 0) return kNone;
    std::size_t name = open - 1;
    if (source.at(name) == ">") {  // « query<T>( »
        while (name > 0 && source.at(name) != "<") --name;
        if (name > 0) --name;
    }
    return isRunner(source.at(name)) ? open : kNone;
}

/// La variable qui reçoit le texte écrit en `i` ; vide s'il n'est pas affecté.
std::string receivingName(const Source& source, std::size_t i) {
    const std::size_t equal = previous(source, i);
    if (source.at(equal) != "=" && source.at(equal) != ":=") return {};
    std::size_t target = previous(source, equal);
    if (target != kNone && source.at(previous(source, target)) == ":") {  // « q: string = »
        target = previous(source, previous(source, target));
    }
    return std::string(source.at(target));
}

}  // namespace

std::vector<std::size_t> executionsOf(const Source& source, const Project& project,
                                      const Literal& literal) {
    const std::size_t i = literal.token;
    if (isAssembled(source, i)) return {};
    if (const std::size_t call = executingCall(source, i); call != kNone) return {call};
    const std::string name = receivingName(source, i);
    if (name.empty()) return {};
    const FunctionInfo* function =
        innermost(project, source.path, source.lexed.tokens[i].offset);
    const std::size_t end = function ? function->endOffset : source.text.size();

    std::vector<std::size_t> calls;
    for (std::size_t at = i + 1; at < source.size() && source.lexed.tokens[at].offset < end; ++at) {
        const Token& token = source.lexed.tokens[at];
        if (token.kind == TokenKind::String && cites(token.text, name)) return {};
        if (token.text != name) continue;
        const std::string_view next = source.at(at + 1);
        if (next == "=" || next == ":=") break;  // Un autre texte prend le nom.
        const std::size_t call = executingCall(source, at);
        if (call == kNone) return {};
        calls.push_back(call);
    }
    return calls;
}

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

bool isScratchTable(const std::string& table) {
    return std::ranges::any_of(std::initializer_list<std::string_view>{"tmp", "temp", "staging",
                                                                       "cache"},
                               [&](std::string_view part) {
                                   return table.find(part) != std::string::npos;
                               });
}

bool isSkipped(const std::string& path) {
    const std::string lower = lowercase(path);
    return isAuxiliary(path) || lower.find("migration") != std::string::npos ||
           lower.find("seed") != std::string::npos;
}

}  // namespace dragon_eyes::sql
