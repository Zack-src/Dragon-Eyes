#include "parser/include_usage.hpp"

#include <algorithm>
#include <optional>

#include "util/files.hpp"
#include "util/lexer.hpp"

namespace dragon_eyes {

namespace {

std::string stemOf(const std::string& path) {
    const std::string name = path.substr(path.rfind('/') + 1);
    return name.substr(0, name.find('.'));
}

/// Les fichiers sans extension sont les en-têtes standards.
bool looksLikeHeader(const std::string& spelling) {
    const std::string name = spelling.substr(spelling.rfind('/') + 1);
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) return true;
    const std::string extension = lowercase(name.substr(dot));
    return extension == ".h" || extension == ".hpp" || extension == ".hh" || extension == ".hxx";
}

bool isPrecompiledHeader(const std::string& spelling) {
    const std::string stem = lowercase(stemOf(spelling));
    return stem == "pch" || stem == "stdafx" || stem == "precompiled";
}

/// Symboles que la norme place dans un en-tête, mais que les bibliothèques déclarent souvent
/// ailleurs : l'inclusion est correcte même si le compilateur trouve le symbole autrement.
bool declaresOneOf(const std::string& header, const std::unordered_set<std::string>& names) {
    static const std::map<std::string, std::vector<const char*>> standard{
        {"algorithm",
         {"min",         "max",         "minmax",      "clamp",        "copy",        "fill",
          "equal",       "move",        "find",        "find_if",      "find_if_not", "any_of",
          "all_of",      "none_of",     "count_if",    "sort",         "stable_sort", "transform",
          "for_each",    "replace",     "reverse",     "unique",       "remove_if",   "max_element",
          "min_element", "lower_bound", "upper_bound", "binary_search"}},
        {"chrono", {"chrono"}},
        {"cmath", {"abs", "fabs", "sqrt", "pow", "floor", "ceil", "round", "lround", "isnan"}},
        // La STL de MSVC déclare condition_variable dans <mutex>.
        {"condition_variable", {"condition_variable", "condition_variable_any", "cv_status"}},
        {"compare", {"strong_ordering", "weak_ordering", "partial_ordering"}},
        {"cstddef", {"size_t", "ptrdiff_t", "nullptr_t", "byte", "max_align_t", "offsetof"}},
        {"cstdint",
         {"int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
          "intptr_t", "uintptr_t", "intmax_t", "uintmax_t"}},
        {"cstdio", {"printf", "fprintf", "snprintf", "puts", "fputs", "FILE", "stdout", "stderr"}},
        {"cstdlib", {"malloc", "free", "getenv", "system", "exit", "abort", "abs", "size_t"}},
        {"cstring", {"memcpy", "memset", "memmove", "strlen", "strcmp", "size_t"}},
        {"exception", {"exception", "exception_ptr", "terminate", "current_exception"}},
        {"filesystem", {"filesystem"}},
        {"functional", {"function", "hash", "less", "greater", "invoke", "ref", "equal_to"}},
        {"initializer_list", {"initializer_list"}},
        {"iterator", {"begin", "end", "size", "back_inserter", "next", "prev", "distance"}},
        {"memory", {"unique_ptr", "shared_ptr", "make_unique", "make_shared", "allocator"}},
        {"new", {"operator new", "bad_alloc", "nothrow"}},
        {"ostream", {"ostream", "basic_ostream", "endl", "flush"}},
        {"stdexcept", {"runtime_error", "logic_error", "invalid_argument", "out_of_range"}},
        {"string", {"string", "basic_string", "to_string", "wstring", "getline", "stoul", "stoi"}},
        {"tuple", {"tuple", "tie", "make_tuple", "get", "apply"}},
        {"utility",
         {"move", "forward", "swap", "pair", "exchange", "make_pair", "as_const", "declval"}},
    };
    static const std::map<std::string, std::string> legacy{
        {"stddef.h", "cstddef"}, {"stdint.h", "cstdint"}, {"stdio.h", "cstdio"},
        {"stdlib.h", "cstdlib"}, {"string.h", "cstring"}, {"math.h", "cmath"}};
    const auto modern = legacy.find(header);
    const auto entry = standard.find(modern == legacy.end() ? header : modern->second);
    return entry != standard.end() && std::ranges::any_of(entry->second, [&](const char* name) {
               return names.contains(name);
           });
}

std::string lineOf(const std::string& source, unsigned line) {
    const auto lines = split(source, '\n');
    return line == 0 || line > lines.size() ? std::string{} : std::string(lines[line - 1]);
}

/// Identifiants employés par les #if, #ifdef et #elif d'un fichier.
std::unordered_set<std::string> conditionNames(std::string_view source) {
    std::unordered_set<std::string> names;
    for (const std::string_view raw : split(source, '\n')) {
        const std::string line = trim(raw);
        if (!line.starts_with('#')) continue;
        const std::string directive = trim(std::string_view(line).substr(1));
        if (!directive.starts_with("if") && !directive.starts_with("elif")) continue;
        const LexedFile lexed = lex(directive);
        for (const Token& token : lexed.tokens) {
            if (token.kind == TokenKind::Identifier) names.emplace(token.text);
        }
    }
    return names;
}

}  // namespace

IncludeUsage::FileId IncludeUsage::idOf(CXFile file) {
    if (file == nullptr) return kUnknown;
    const auto [known, inserted] = ids_.try_emplace(file, kUnknown);
    if (inserted) {
        // Un même fichier peut avoir plusieurs CXFile, selon le chemin qui y a mené.
        std::string name = take(clang_File_tryGetRealPathName(file));
        if (name.empty()) name = take(clang_getFileName(file));
        name = lowercase(toUtf8(normalized(fromUtf8(name))));
        known->second = paths_.try_emplace(std::move(name), paths_.size() + 1).first->second;
    }
    return known->second;
}

IncludeUsage::FileId IncludeUsage::fileOf(CXCursor declaration) {
    CXFile file = nullptr;
    clang_getSpellingLocation(clang_getCursorLocation(declaration), &file, nullptr, nullptr,
                              nullptr);
    return idOf(file);
}

void IncludeUsage::inclusion(CXCursor directive) {
    const CXFile target = clang_getIncludedFile(directive);
    if (target == nullptr) return;
    const Position position = positionOf(clang_getCursorLocation(directive));
    const FileId from = idOf(position.file);
    included_[from].push_back(idOf(target));
    const std::string& path = context_.projectPath(position.file);
    if (!path.empty()) directives_.push_back({from, idOf(target), path, position.line});
}

void IncludeUsage::use(FileId user, CXCursor declaration) {
    if (clang_Cursor_isNull(declaration) != 0 || clang_isInvalid(declaration.kind) != 0 ||
        declaration.kind == CXCursor_Namespace || !seen_[user].insert(keyOf(declaration)).second) {
        return;
    }
    auto& needs = needs_[user];
    needs.insert(fileOf(declaration));
    // Une déclaration anticipée ne dispense pas d'inclure la définition.
    needs.insert(fileOf(clang_getCursorDefinition(declaration)));
    needs.insert(fileOf(clang_getCanonicalCursor(declaration)));
    needs.insert(fileOf(templateOrSelf(declaration)));
}

/// libclang ne mentionne pas toujours un type venu d'une déclaration using.
void IncludeUsage::useType(FileId user, CXCursor declaration) {
    CXType type = isFunctionKind(declaration.kind) ? clang_getCursorResultType(declaration)
                                                   : clang_getCursorType(declaration);
    // clang_getPointeeType() boucle sans fin sur un `auto` non déduit : ne l'appeler qu'à bon
    // escient.
    while (type.kind == CXType_Pointer || type.kind == CXType_LValueReference ||
           type.kind == CXType_RValueReference) {
        type = clang_getPointeeType(type);
    }
    use(user, clang_getTypeDeclaration(type));
}

void IncludeUsage::visit(CXCursor top) {
    struct Walk {
        IncludeUsage* self;
        FileId user;
    } walk{this, idOf(positionOf(clang_getCursorLocation(top)).file)};
    needs_[walk.user];  // Le fichier contient autre chose que des inclusions.

    const auto visitor = [](CXCursor cursor, CXCursor, CXClientData data) {
        const auto& [self, user] = *static_cast<Walk*>(data);
        if (cursor.kind == CXCursor_OverloadedDeclRef) {
            for (unsigned i = 0; i < clang_getNumOverloadedDecls(cursor); ++i) {
                self->use(user, clang_getOverloadedDecl(cursor, i));
            }
        } else {
            self->use(user, clang_getCursorReferenced(cursor));
        }
        if (clang_isDeclaration(cursor.kind) != 0) self->useType(user, cursor);
        return CXChildVisit_Recurse;
    };
    visitor(top, top, &walk);
    clang_visitChildren(top, visitor, &walk);
}

/// Une macro testée par #if ne laisse aucune trace dans l'AST.
void IncludeUsage::useConditions(const std::vector<CXCursor>& top) {
    std::unordered_map<std::string, std::vector<FileId>> users;
    std::unordered_set<FileId> done;
    for (const Directive& directive : directives_) {
        if (!done.insert(directive.from).second) continue;
        const auto source = readFile(context_.root() / fromUtf8(directive.path));
        for (const auto& name : conditionNames(source.value_or(""))) {
            users[name].push_back(directive.from);
        }
    }
    if (users.empty()) return;
    for (const CXCursor cursor : top) {
        if (cursor.kind != CXCursor_MacroDefinition) continue;
        const auto known = users.find(spelling(cursor));
        if (known == users.end()) continue;
        for (const FileId user : known->second) needs_[user].insert(fileOf(cursor));
    }
}

/// Nombre d'inclusions à traverser pour atteindre chaque fichier.
std::unordered_map<IncludeUsage::FileId, std::size_t> IncludeUsage::distancesFrom(
    const Directive& directive) const {
    std::unordered_map<FileId, std::size_t> distances{{directive.target, 0}};
    std::vector<FileId> queue{directive.target};
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto next = included_.find(queue[i]);
        if (next == included_.end()) continue;
        const std::size_t distance = distances.at(queue[i]) + 1;
        for (const FileId target : next->second) {
            if (target == directive.from) continue;
            if (distances.try_emplace(target, distance).second) queue.push_back(target);
        }
    }
    return distances;
}

bool IncludeUsage::isKeptOnPurpose(const Directive& directive, const Include& include) const {
    // Des macros seules configurent souvent les en-têtes inclus ensuite.
    if (!declaring_.contains(directive.target) || !looksLikeHeader(include.spelling) ||
        isPrecompiledHeader(include.spelling) ||
        stemOf(include.spelling) == stemOf(directive.path)) {
        return true;
    }
    const auto source = readFile(context_.root() / fromUtf8(directive.path));
    const std::string line = lineOf(source.value_or(""), directive.line);
    return line.find("IWYU pragma") != std::string::npos ||
           line.find("NOLINT") != std::string::npos;
}

/// Une inclusion sert si c'est d'elle, au plus court, que vient un en-tête nécessaire.
std::vector<bool> IncludeUsage::usedDirectives(const std::vector<const Directive*>& directives) {
    const FileId file = directives.front()->from;
    std::vector<std::unordered_map<FileId, std::size_t>> distances;
    distances.reserve(directives.size());
    for (const Directive* directive : directives) distances.push_back(distancesFrom(*directive));
    std::vector<bool> used(directives.size(), false);
    for (const FileId need : needs_[file]) {
        // À distance égale, l'en-tête le plus léger suffit : l'autre pourrait être retiré.
        using Cost = std::pair<std::size_t, std::size_t>;
        std::vector<std::optional<Cost>> costs;
        costs.reserve(distances.size());
        std::optional<Cost> cheapest;
        for (const auto& reached : distances) {
            const auto it = reached.find(need);
            auto& cost = costs.emplace_back();
            if (it == reached.end()) continue;
            cost.emplace(it->second, reached.size());
            if (!cheapest || *cost < *cheapest) cheapest = cost;
        }
        for (std::size_t i = 0; cheapest && i < costs.size(); ++i) {
            if (costs[i] == cheapest) used[i] = true;
        }
    }
    return used;
}

void IncludeUsage::markFile(const std::vector<const Directive*>& directives,
                            std::vector<Include>& includes) {
    const std::vector<bool> used = usedDirectives(directives);
    if (std::ranges::find(used, false) == used.end()) return;
    const auto source = readFile(context_.root() / fromUtf8(directives.front()->path));
    const LexedFile lexed = lex(source ? *source : std::string_view{});
    std::unordered_set<std::string> identifiers;
    for (const Token& token : lexed.tokens) identifiers.emplace(token.text);
    // Le préambule d'un module C++20 inclut tout ce dont dépendent les en-têtes exportés.
    if (identifiers.contains("module")) return;
    for (std::size_t i = 0; i < directives.size(); ++i) {
        for (Include& include : includes) {
            if (used[i] || include.line != directives[i]->line) continue;
            // Un nom cité sans être résolu l'est sans doute dans du code réservé à un autre
            // système.
            const bool mentioned = std::ranges::any_of(
                names_[directives[i]->target],
                [&](const std::string& name) { return identifiers.contains(name); });
            include.used = mentioned || declaresOneOf(include.spelling, identifiers) ||
                           isKeptOnPurpose(*directives[i], include);
        }
    }
}

void IncludeUsage::declare(CXCursor declaration) {
    const FileId file = fileOf(declaration);
    if (clang_isPreprocessing(declaration.kind) == 0) declaring_.insert(file);
    if (!context_.inProject(declaration)) return;
    if (declaration.kind == CXCursor_Namespace || declaration.kind == CXCursor_LinkageSpec) {
        for (const CXCursor child : childrenOf(declaration)) declare(child);
    } else {
        names_[file].insert(spelling(declaration));
    }
}

void IncludeUsage::markUnused(const std::vector<CXCursor>& top,
                              std::map<std::string, std::vector<Include>>& includes) {
    useConditions(top);
    for (const CXCursor cursor : top) declare(cursor);
    std::map<std::string, std::vector<const Directive*>> byFile;
    for (const Directive& directive : directives_) {
        // Un fichier qui ne fait que regrouper des en-têtes n'a pas à s'en servir.
        if (declaring_.contains(directive.from)) byFile[directive.path].push_back(&directive);
    }
    for (const auto& [path, directives] : byFile) markFile(directives, includes[path]);
}

}  // namespace dragon_eyes
