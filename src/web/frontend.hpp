// Ce que partagent les frontaux fondés sur tree-sitter : trouver les sources, les lire en
// parallèle, relier les noms puis verser les modules dans le modèle.
#pragma once

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "dragon_eyes/model.hpp"
#include "util/files.hpp"
#include "util/parallel.hpp"
#include "web/module.hpp"

namespace dragon_eyes::web {

/// `target` s'il est une source acceptée, sinon les sources acceptées du dossier.
template <typename Accept>
std::vector<std::filesystem::path> walkSources(const std::filesystem::path& target,
                                               const std::vector<std::string>& exclude,
                                               const Accept& accept) {
    namespace fs = std::filesystem;
    std::vector<fs::path> found;
    std::error_code error;
    if (!fs::is_directory(target, error)) {
        // Un fichier désigné par son nom est analysé, quelle que soit sa taille.
        if (fs::is_regular_file(target, error) && accept(target)) found.push_back(target);
        return found;
    }
    fs::recursive_directory_iterator it(target, fs::directory_options::skip_permission_denied,
                                        error);
    for (const fs::recursive_directory_iterator end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (isExcluded(exclude, toUtf8(it->path().lexically_relative(target)))) {
            if (it->is_directory(ignored)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ignored) && accept(it->path())) found.push_back(it->path());
    }
    std::ranges::sort(found);
    return found;
}

/// `read(chemin, chemin relatif, texte)` sur chaque fichier, en parallèle.
template <typename Read>
std::vector<Module> readModules(const std::vector<std::filesystem::path>& files,
                                const std::filesystem::path& root, unsigned jobs,
                                const Read& read) {
    std::vector<Module> modules(files.size());
    parallelFor(files.size(), jobs, [&](std::size_t i) {
        std::string path = relativeTo(root, files[i]);
        if (path.empty()) path = toUtf8(files[i]);
        modules[i] = read(files[i], path, readFile(files[i]).value_or(""));
    });
    return modules;
}

/// Traduit les mentions d'un module en références et appels. `targets` désigne les fonctions
/// visées, `describe` complète chaque appel.
template <typename Targets, typename Describe>
void linkReferences(Module& module, const Targets& targets, const Describe& describe) {
    for (std::size_t i = 0; i < module.functions.size(); ++i) {
        FunctionInfo& function = module.functions[i];
        for (const Reference& reference : module.references[i]) {
            for (const FunctionInfo* target : targets(&function, reference)) {
                if (target->id == function.id && !reference.call) continue;
                function.references.push_back(target->id);
                if (!reference.call) continue;
                Call call;
                call.calleeId = target->id;
                call.calleeName = target->qualifiedName;
                call.location = reference.location;
                call.loopDepth = reference.loopDepth;
                describe(call, reference, *target);
                function.calls.push_back(std::move(call));
            }
        }
    }
    for (const Reference& reference : module.topLevel) {
        for (const FunctionInfo* target : targets(nullptr, reference)) {
            module.file.references.push_back(target->id);
        }
    }
}

/// Verse les modules dans le projet et signale ceux qui n'ont pu être lus en entier.
inline void addModules(std::vector<Module>& modules, Project& project,
                       std::vector<std::string>& notes) {
    const auto move = [](auto& to, auto& from) {
        std::ranges::move(from, std::back_inserter(to));
    };
    std::size_t broken = 0;
    std::string example;
    for (Module& module : modules) {
        if (module.broken && broken++ == 0) example = module.file.path;
        project.files.push_back(std::move(module.file));
        move(project.functions, module.functions);
        move(project.classes, module.classes);
        move(project.globals, module.globals);
    }
    project.units += modules.size();
    project.incompleteUnits += broken;
    if (broken > 0) {
        notes.push_back(std::to_string(broken) +
                        " fichier(s) lus partiellement (syntaxe), par exemple " + example);
    }
}

}  // namespace dragon_eyes::web
