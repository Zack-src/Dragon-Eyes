#include "parser/taint_catalog.hpp"

#include <algorithm>
#include <array>
#include <map>

#include "parser/expressions.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

constexpr std::size_t kAll = ArgumentRange::kAll;
using Kind = FlowSink::Kind;

struct KnownSink {
    Kind kind;
    const char* label;
    ArgumentRange arguments;
};

/// Fonctions C et Windows, reconnues à leur seul nom.
const KnownSink* findFunction(const std::string& name) {
    struct Group {
        KnownSink sink;
        NameSet names;
    };
    static const std::array groups{
        Group{{Kind::Value, "commande passée à ", {}},
              {"system", "popen", "_popen", "_wsystem", "execl", "execlp", "execle", "execv",
               "execvp", "execve", "WinExec", "ShellExecuteA", "ShellExecuteW", "CreateProcessA",
               "CreateProcessW", "dlopen", "LoadLibraryA", "LoadLibraryW"}},
        Group{{Kind::Value, "copie non bornée par ", {1, kAll}},
              {"strcpy", "strcat", "sprintf", "vsprintf", "wcscpy", "wcscat"}},
        Group{{Kind::Value, "taille passée à ", {0, 1}}, {"malloc", "alloca", "_alloca"}},
        Group{{Kind::Value, "taille passée à ", {2, 3}}, {"memcpy", "memmove", "memset"}},
        Group{{Kind::Query, "", {1, 2}},
              {"sqlite3_exec", "sqlite3_prepare", "sqlite3_prepare_v2", "sqlite3_prepare_v3",
               "sqlite3_prepare16_v2", "sqlite3_get_table", "mysql_query", "mysql_real_query",
               "mysql_stmt_prepare", "PQexec", "PQexecParams", "PQsendQuery", "SQLExecDirect",
               "SQLExecDirectA", "SQLExecDirectW", "SQLPrepare", "SQLPrepareA", "SQLPrepareW"}},
        Group{{Kind::Query, "", {2, 3}}, {"PQprepare"}},
        Group{{Kind::Path, "", {0, 1}},
              {"fopen", "_wfopen", "freopen", "creat", "unlink", "rmdir", "CreateFileA",
               "CreateFileW", "DeleteFileA", "DeleteFileW", "basic_ifstream", "basic_ofstream",
               "basic_fstream"}},
        Group{{Kind::Path, "", {0, 2}}, {"CopyFileA", "CopyFileW", "MoveFileA", "MoveFileW"}},
        Group{{Kind::Log, "", {0, kAll}},
              {"printf", "puts", "OutputDebugStringA", "OutputDebugStringW"}},
        Group{{Kind::Log, "", {1, kAll}}, {"syslog"}}};
    const auto group = std::ranges::find_if(
        groups, [&](const Group& candidate) { return candidate.names.contains(name); });
    return group == groups.end() ? nullptr : &group->sink;
}

const KnownSink* findFileFunction(const std::string& qualified, const std::string& name,
                                  std::size_t count) {
    static const KnownSink path{Kind::Path, "", {0, 1}};
    static const KnownSink twoPaths{Kind::Path, "", {0, 2}};
    if (name == "open") {
        const bool opensFile =
            qualified == "open" || qualified.find("stream::open") != std::string::npos;
        return opensFile ? &path : nullptr;
    }
    if (qualified.starts_with("std::filesystem::")) {
        const bool two = name == "rename" || name == "copy" || name == "copy_file";
        return two ? &twoPaths : &path;
    }
    // remove() et rename() de <cstdio>, à ne pas confondre avec l'algorithme std::remove().
    const bool isC = qualified == name || qualified == "std::" + name;
    if (isC && name == "remove" && count == 1) return &path;
    return isC && name == "rename" && count == 2 ? &twoPaths : nullptr;
}

/// Fonctions au nom trop courant (open, remove, exec, info...) pour s'y fier sans leur classe ou
/// leur espace de noms.
const KnownSink* findQualified(CXCursor call, const std::string& name, std::size_t count) {
    static const KnownSink query{Kind::Query, "", {0, 1}};
    static const KnownSink log{Kind::Log, "", {0, kAll}};
    static const NameSet queries{"exec",          "exec0",           "exec1",   "exec_params",
                                 "execute",       "executeQuery",    "prepare", "executeUpdate",
                                 "executeAndGet", "prepareStatement"};
    static const NameSet files{"open", "remove",    "remove_all",       "rename",
                               "copy", "copy_file", "create_directory", "create_directories"};
    static const NameSet logs{"trace", "debug",    "info",  "warn",
                              "error", "critical", "print", "println"};
    const bool isQuery = queries.contains(name);
    const bool isFile = files.contains(name);
    if (!isQuery && !isFile && !logs.contains(name)) return nullptr;

    const CXCursor callee = clang_getCursorReferenced(call);
    if (clang_Cursor_isNull(callee) != 0) return nullptr;
    const std::string qualified = qualifiedName(templateOrSelf(callee));
    if (isFile) return findFileFunction(qualified, name, count);
    if (isQuery) {
        const bool isDatabase = std::ranges::any_of(
            std::array{"pqxx::", "QSqlQuery::", "QSqlDatabase::", "sql::", "SQLite::"},
            [&](const char* prefix) { return qualified.starts_with(prefix); });
        return isDatabase ? &query : nullptr;
    }
    const bool isLog = qualified.starts_with("spdlog::") || qualified == "std::print" ||
                       qualified == "std::println";
    return isLog ? &log : nullptr;
}

/// Écriture dans un flux : ne compte que si c'est l'écran ou un journal.
std::optional<Sink> findStreamSink(const std::string& name, const std::vector<CXCursor>& arguments,
                                   const SourceText& source) {
    if (arguments.size() < 2) return std::nullopt;
    if (name == "operator<<") {
        const std::string_view stream = source.text(arguments[0]);
        if (!isLogStream(stream)) return std::nullopt;
        return Sink{
            Kind::Log, std::string(stream.substr(0, stream.find_first_of(" <\r\n"))), {1, 2}};
    }
    const bool streamFirst = name == "fprintf";
    const std::string_view target = source.text(arguments[streamFirst ? 0 : 1]);
    if (target != "stderr" && target != "stdout") return std::nullopt;
    return Sink{Kind::Log, name + "()", streamFirst ? ArgumentRange{1, kAll} : ArgumentRange{0, 1}};
}

}  // namespace

std::vector<CXCursor> select(const std::vector<CXCursor>& arguments, ArgumentRange range) {
    const std::size_t last = std::min(range.last, arguments.size());
    const std::size_t first = std::min(range.first, last);
    return {arguments.begin() + static_cast<std::ptrdiff_t>(first),
            arguments.begin() + static_cast<std::ptrdiff_t>(last)};
}

std::optional<Sink> findSink(CXCursor call, const std::string& name, const SourceText& source) {
    const auto arguments = argumentsOf(call);
    if (name == "operator<<" || name == "fprintf" || name == "fputs") {
        return findStreamSink(name, arguments, source);
    }
    const KnownSink* known = findFunction(name);
    if (known == nullptr) known = findQualified(call, name, arguments.size());
    if (known == nullptr) return std::nullopt;
    const std::string shown = name.starts_with("basic_") ? "std::" + name.substr(6) : name + "()";
    return Sink{known->kind, known->label + shown, known->arguments};
}

const ArgumentRange* findSource(const std::string& name) {
    static const std::map<std::string, ArgumentRange> sources{
        {"fgets", {0, 1}},   {"gets", {0, 1}},     {"fread", {0, 1}},
        {"recv", {1, 2}},    {"read", {1, 2}},     {"recvfrom", {1, 2}},
        {"getline", {1, 2}}, {"scanf", {1, kAll}}, {"fscanf", {2, kAll}}};
    const auto source = sources.find(name);
    return source == sources.end() ? nullptr : &source->second;
}

const ArgumentRange* findCopy(const std::string& name) {
    static const std::map<std::string, ArgumentRange> copies{
        {"strcpy", {1, 2}},     {"strncpy", {1, 2}},     {"strcat", {1, 2}},    {"strncat", {1, 2}},
        {"wcscpy", {1, 2}},     {"wcscat", {1, 2}},      {"memcpy", {1, 2}},    {"memmove", {1, 2}},
        {"sprintf", {1, kAll}}, {"snprintf", {2, kAll}}, {"operator+=", {1, 2}}};
    const auto copy = copies.find(name);
    return copy == copies.end() ? nullptr : &copy->second;
}

bool isSafeResult(const std::string& name) {
    static const NameSet exact{"strlen",    "wcslen",   "strnlen", "size",      "length",  "empty",
                               "to_string", "filename", "stem",    "extension", "basename"};
    if (exact.contains(name)) return true;
    const std::string lower = lowercase(name);
    if (lower.find("decrypt") != std::string::npos) return false;
    return std::ranges::any_of(
        std::array{"hash", "hmac", "encrypt", "bcrypt", "redact", "mask", "censor", "escape",
                   "quote", "sanitize"},
        [&](const char* word) { return lower.find(word) != std::string::npos; });
}

bool isLogStream(std::string_view stream) {
    if (stream.starts_with("std::")) stream.remove_prefix(5);
    return std::ranges::any_of(
        std::array<std::string_view, 10>{"cout", "cerr", "clog", "wcout", "wcerr", "qDebug()",
                                         "qInfo()", "qWarning()", "qCritical()", "LOG("},
        [&](std::string_view name) {
            if (!stream.starts_with(name)) return false;
            // `coutBuffer` n'est pas `cout`.
            const char next = stream.size() > name.size() ? stream[name.size()] : ' ';
            return name.back() == ')' || name.back() == '(' ||
                   std::string_view(" <\r\n").find(next) != std::string_view::npos;
        });
}

}  // namespace dragon_eyes
