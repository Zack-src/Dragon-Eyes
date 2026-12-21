#include "parser/parser.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <tuple>

#include "parser/tu_visitor.hpp"
#include "util/files.hpp"
#include "util/lexer.hpp"
#include "util/parallel.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

const std::vector<std::string>& warningFlags() {
    static const std::vector<std::string> flags{
        "-Wall", "-Wextra", "-Wnull-dereference", "-Wconditional-uninitialized", "-Wfloat-equal",
        "-Wsuggest-override", "-Wformat-nonliteral", "-Wshorten-64-to-32",
        "-Wno-unknown-warning-option", "-Wno-unused-command-line-argument",
        "-Wno-pragma-once-outside-header", "-Wno-unknown-pragmas", "-Wno-ignored-pragma-intrinsic",
        "-Wno-microsoft", "-Wno-unused-function",
        // Le compilateur du projet les admet : MSVC accepte du C++17 en mode C++14.
        "-Wno-c++14-extensions", "-Wno-c++17-extensions", "-Wno-c++20-extensions",
        "-Wno-c++23-extensions",
        "-Wno-unneeded-internal-declaration",  // Voir maint-dead-code.
        "-Wno-range-loop-construct",           // Fait double emploi avec perf-range-copy.
        "-D_CRT_SECURE_NO_WARNINGS",           // security-dangerous-function est plus précise.
        "-ferror-limit=0",
        // La STL de MSVC refuse un clang plus ancien que prévu, même s'il sait la lire.
        "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"};
    return flags;
}

/// En-têtes internes de clang (stddef.h...), introuvables si libclang a été déplacée.
std::string resourceDirectory() {
    const fs::path bundled = executableDirectory() / "clang-resource";
    std::error_code error;
    if (fs::exists(bundled / "include", error)) return toUtf8(bundled);
#ifdef DRAGON_EYES_CLANG_RESOURCE_DIR
    const fs::path configured = fromUtf8(DRAGON_EYES_CLANG_RESOURCE_DIR);
    if (fs::exists(configured / "include", error)) return toUtf8(configured);
#endif
    return {};
}

TuResult parseOnce(const TranslationUnit& unit, const fs::path& root, const Config& config) {
    static const std::string resources = resourceDirectory();
    std::vector<std::string> storage = unit.arguments;
    storage.insert(storage.end(), warningFlags().begin(), warningFlags().end());
    if (!resources.empty()) storage.insert(storage.end(), {"-resource-dir", resources});
    std::vector<const char*> arguments;
    arguments.reserve(storage.size());
    for (const auto& argument : storage) arguments.push_back(argument.c_str());

    TuResult result;
    CXIndex index = clang_createIndex(0, 0);
    CXTranslationUnit translation = nullptr;
    const CXErrorCode error = clang_parseTranslationUnit2(
        index, toUtf8(unit.file).c_str(), arguments.data(), static_cast<int>(arguments.size()),
        nullptr, 0, CXTranslationUnit_DetailedPreprocessingRecord | CXTranslationUnit_KeepGoing,
        &translation);
    if (error == CXError_Success && translation != nullptr) {
        const bool isC = isCFile(unit.file) ||
                         std::ranges::find(unit.arguments, "-xc-header") != unit.arguments.end();
        TuContext context(translation, root, config, !isC);
        result = TuVisitor(context).run();
        clang_disposeTranslationUnit(translation);
    } else {
        result.failed = true;
    }
    clang_disposeIndex(index);
    return result;
}

/// Un projet dont la configuration demande une norme trop ancienne pour son propre code (une
/// configuration Debug oubliée, par exemple) est relu en C++20 si cela l'éclaire.
TuResult parseUnit(const TranslationUnit& unit, const fs::path& root, const Config& config) {
    TuResult result = parseOnce(unit, root, config);
    if (result.errors == 0 || !config.standard.empty() || isCFile(unit.file)) return result;
    TranslationUnit newer = unit;
    bool older = false;
    for (std::string& argument : newer.arguments) {
        for (const std::string_view old : {"11", "14", "17"}) {
            const std::string plain = "-std=c++" + std::string(old);
            const std::string gnu = "-std=gnu++" + std::string(old);
            if (argument != plain && argument != gnu) continue;
            argument = argument == gnu ? "-std=gnu++20" : "-std=c++20";
            older = true;
        }
    }
    if (!older) return result;
    TuResult retried = parseOnce(newer, root, config);
    if (retried.failed || retried.errors >= result.errors) return result;
    retried.newerStandard = true;
    return retried;
}

/// Assemble les résultats partiels ; le premier arrivé fait foi pour les doublons dus aux
/// en-têtes inclus plusieurs fois.
class Merger {
    using Renames = std::map<std::string, std::string>;

public:
    explicit Merger(Project& project) : project_(project) {}

    void add(TuResult&& unit) {
        const Renames renamed = resolveConflicts(unit);
        for (auto& function : unit.functions) addFunction(std::move(function), renamed);
        for (auto& global : unit.globals) {
            rename(renamed, global.id);
            if (globals_.try_emplace(global.id, project_.globals.size()).second) {
                project_.globals.push_back(std::move(global));
            }
        }
        appendNew(unit.classes, project_.classes, classes_, &ClassInfo::id);
        appendNew(
            unit.diagnostics, project_.diagnostics, diagnostics_, [](const CompilerDiagnostic& d) {
                return std::tuple(d.flag, d.location.file, d.location.line, d.location.column);
            });
        for (auto& entry : unit.includes) {
            const std::string& path = entry.first;
            for (auto& include : entry.second) addInclude(path, std::move(include));
        }
        for (auto& entry : unit.facts) {
            const std::string& path = entry.first;
            appendNew(entry.second, files_[path].facts, facts_, [&path](const Fact& f) {
                return std::tuple(path, f.kind, f.location.line, f.location.column);
            });
        }
        for (const auto& [path, ids] : unit.references) {
            references_[path].insert(ids.begin(), ids.end());
        }
        for (const auto& path : unit.visitedFiles) files_[path];
    }

    void addFile(const std::string& path) { files_[path]; }

    void finish(const fs::path& root) {
        for (auto& [path, file] : files_) {
            file.path = path;
            file.isHeader = isHeaderFile(fromUtf8(path));
            const std::string source = readFile(root / fromUtf8(path)).value_or("");
            const LexedFile lexed = lex(source);
            file.lines = lexed.lines;
            file.codeLines = lexed.codeLines;
            file.commentLines = lexed.commentLines;
            file.hasIncludeGuard = lexed.hasIncludeGuard;
            std::ranges::sort(file.includes, {}, &Include::line);
            file.references.assign(references_[path].begin(), references_[path].end());
            project_.files.push_back(std::move(file));
        }
    }

    bool visited(const std::string& path) const { return files_.contains(path); }

private:
    /// Déplace de `from` vers `to` les éléments dont l'identité n'a pas encore été vue.
    template <typename Item, typename Seen, typename Identity>
    static void appendNew(std::vector<Item>& from, std::vector<Item>& to, Seen& seen,
                          const Identity& identity) {
        for (auto& item : from) {
            if (seen.insert(std::invoke(identity, item)).second) to.push_back(std::move(item));
        }
    }

    /// Une inclusion utile dans au moins une unité est utile.
    void addInclude(const std::string& path, Include&& include) {
        auto& known = files_[path].includes;
        const auto [slot, inserted] =
            includes_.try_emplace(std::tuple(path, include.line, include.spelling), known.size());
        if (inserted) {
            known.push_back(std::move(include));
        } else {
            known[slot->second].used |= include.used;
        }
    }

    void addFunction(FunctionInfo&& function, const Renames& renamed) {
        rename(renamed, function.id);
        for (auto& id : function.references) rename(renamed, id);
        for (auto& call : function.flow.calls) rename(renamed, call.calleeId);
        for (auto& start : function.concurrency.threads) rename(renamed, start.functionId);
        for (auto& access : function.concurrency.accesses) rename(renamed, access.variableId);
        for (auto& call : function.calls) rename(renamed, call.calleeId);
        for (auto& use : function.globals) rename(renamed, use.globalId);
        const auto [slot, inserted] =
            functions_.try_emplace(function.id, project_.functions.size());
        if (inserted) {
            project_.functions.push_back(std::move(function));
        } else if (function.isDefinition && !project_.functions[slot->second].isDefinition) {
            project_.functions[slot->second] = std::move(function);
        }
    }

    static void rename(const Renames& renames, std::string& id) {
        const auto it = renames.find(id);
        if (it != renames.end()) id = it->second;
    }

    /// Deux programmes d'une même solution peuvent définir le même symbole.
    Renames resolveConflicts(const TuResult& unit) const {
        Renames renames;
        for (const auto& function : unit.functions) {
            const auto known = functions_.find(function.id);
            if (!function.isDefinition || known == functions_.end()) continue;
            const FunctionInfo& other = project_.functions[known->second];
            if (other.isDefinition && other.location.file != function.location.file) {
                renames[function.id] = function.id + "@" + function.location.file;
            }
        }
        for (const auto& global : unit.globals) {
            const auto known = globals_.find(global.id);
            if (known == globals_.end() || !global.isStatic) continue;
            if (project_.globals[known->second].location.file != global.location.file) {
                renames[global.id] = global.id + "@" + global.location.file;
            }
        }
        return renames;
    }

    Project& project_;
    std::unordered_map<std::string, std::size_t> functions_;
    std::unordered_map<std::string, std::size_t> globals_;
    std::unordered_set<std::string> classes_;
    std::map<std::string, FileInfo> files_;
    std::set<std::tuple<std::string, std::string, unsigned, unsigned>> diagnostics_;
    std::map<std::tuple<std::string, unsigned, std::string>, std::size_t> includes_;
    std::map<std::string, std::set<std::string>> references_;
    std::set<std::tuple<std::string, FactKind, unsigned, unsigned>> facts_;
};

std::vector<TuResult> parseAll(const std::vector<TranslationUnit>& units, const fs::path& root,
                               const Config& config, const Progress& progress) {
    std::vector<TuResult> results(units.size());
    std::mutex progressMutex;
    std::size_t done = 0;
    parallelFor(units.size(), config.jobs, [&](std::size_t index) {
        results[index] = parseUnit(units[index], root, config);
        if (!progress) return;
        const std::lock_guard lock(progressMutex);
        progress(++done, units.size(), toUtf8(units[index].file.lexically_relative(root)));
    });
    return results;
}

/// Sans fil ni verrou, les accès partagés n'apprennent rien : inutile de les conserver.
void dropSequentialDetails(Project& project) {
    const bool concurrent = std::ranges::any_of(project.functions, [](const FunctionInfo& f) {
        return !f.concurrency.locks.empty() || !f.concurrency.threads.empty();
    });
    if (concurrent) return;
    for (auto& function : project.functions) function.concurrency.accesses.clear();
}

/// En-têtes qu'aucune unité n'inclut : analysés seuls, avec les options d'un voisin.
std::vector<TranslationUnit> orphanHeaders(const ProjectSources& sources, const Merger& merger) {
    std::vector<TranslationUnit> units;
    const bool onlyC =
        !sources.units.empty() &&
        std::ranges::all_of(sources.units, [](const auto& unit) { return isCFile(unit.file); });
    for (const auto& header : sources.headers) {
        if (merger.visited(relativeTo(sources.root, header))) continue;
        TranslationUnit unit{header, {}};
        const auto neighbour = std::ranges::find_if(
            sources.units, [&](const auto& candidate) { return isCFile(candidate.file) == onlyC; });
        if (neighbour != sources.units.end()) unit.arguments = neighbour->arguments;
        unit.arguments.push_back("-I" + toUtf8(header.parent_path()));
        unit.arguments.emplace_back(onlyC ? "-xc-header" : "-xc++-header");
        units.push_back(std::move(unit));
    }
    return units;
}

}  // namespace

Project parseProject(const ProjectSources& sources, const Config& config,
                     std::vector<std::string>& notes, const Progress& progress) {
    Project project;
    project.name = sources.name;
    project.root = toUtf8(sources.root);
    Merger merger(project);

    auto results = parseAll(sources.units, sources.root, config, progress);
    std::size_t incomplete = 0;
    std::size_t newer = 0;
    std::string example;
    for (std::size_t i = 0; i < results.size(); ++i) {
        const std::string path = relativeTo(sources.root, sources.units[i].file);
        merger.addFile(path);
        if (results[i].failed) notes.push_back("Analyse impossible : " + path);
        if (results[i].errors > 0) {
            ++incomplete;
            if (example.empty()) example = results[i].firstError;
        }
        if (results[i].newerStandard) ++newer;
        merger.add(std::move(results[i]));
    }
    if (newer > 0) {
        notes.push_back(std::to_string(newer) +
                        " unité(s) lue(s) en C++20 : la norme demandée par le projet ne les "
                        "compile pas");
    }
    project.units = results.size();
    project.incompleteUnits = incomplete;
    if (incomplete > 0) {
        notes.push_back(std::to_string(incomplete) + " unité(s) sur " +
                        std::to_string(sources.units.size()) +
                        " avec erreurs de compilation, analyse partielle. Ex. " + example);
    }
    // Un en-tête orphelin n'est pas forcément autonome : ses erreurs ne sont pas signalées.
    const auto orphans = orphanHeaders(sources, merger);
    for (auto& result : parseAll(orphans, sources.root, config, progress)) {
        merger.add(std::move(result));
    }
    for (const auto& header : sources.headers) merger.addFile(relativeTo(sources.root, header));
    merger.finish(sources.root);
    dropSequentialDetails(project);
    return project;
}

}  // namespace dragon_eyes
