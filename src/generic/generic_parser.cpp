#include "generic/generic_parser.hpp"

#include <algorithm>
#include <set>
#include <unordered_map>

#include "generic/reader.hpp"
#include "util/files.hpp"
#include "web/frontend.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

using generic::Language;

/// Au-delà, c'est un fichier produit par un outil.
constexpr std::uintmax_t kMaxFileSize = 1024 * 1024;

bool isAnalyzable(const fs::path& file) {
    std::error_code error;
    return generic::languageOf(file) != nullptr && fs::file_size(file, error) <= kMaxFileSize &&
           !error;
}

std::vector<std::string> exclusions(const Config& config) {
    std::vector<std::string> patterns = config.exclude;
    // Ces noms désignent des sorties en C++, mais souvent des sources ailleurs.
    std::erase_if(patterns, [](const std::string& pattern) {
        return pattern == "packages" || pattern == "bin" || pattern == "external";
    });
    for (const Language& language : generic::languages()) {
        patterns.insert(patterns.end(), language.exclude.begin(), language.exclude.end());
    }
    return patterns;
}

std::string parentOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

std::string under(const std::string& folder, const std::string& path) {
    return folder.empty() ? path : folder + "/" + path;
}

using Targets = std::vector<const FunctionInfo*>;

/// Dossier des sous-modules d'un fichier : « a/mod.rs » ouvre « a/ », « a/b.rs » ouvre « a/b/ ».
std::string moduleFolder(const std::string& path) {
    const std::string stem = toUtf8(fromUtf8(path).stem());
    if (stem == "mod" || stem == "lib" || stem == "main") return parentOf(path);
    return under(parentOf(path), stem);
}

/// Relie les modules : imports, appels et héritage.
class Linker {
public:
    explicit Linker(std::vector<web::Module>& modules) : modules_(modules) {
        for (std::size_t i = 0; i < modules.size(); ++i) {
            files_.emplace(modules[i].file.path, i);
        }
    }

    void run() {
        for (auto& module : modules_) resolveIncludes(module);
        collectPackages();
        for (const auto& module : modules_) markReexports(module);
        for (auto& module : modules_) link(module);
    }

private:
    /// Fichier du module `name` (« a.b », « ..c ») vu depuis `from`, ou vide.
    std::string find(const std::string& from, std::string name) const {
        const Language& language = *generic::languageOf(fromUtf8(from));
        std::size_t level = 0;
        while (level < name.size() && name[level] == '.') ++level;
        name.erase(0, level);
        std::ranges::replace(name, '.', '/');
        std::string folder = parentOf(from);
        if (level > 0) {
            for (std::size_t i = 1; i < level; ++i) folder = parentOf(folder);
            return fileAt(language, under(folder, name));
        }
        // Un module absolu part d'un des dossiers qui contiennent le fichier.
        while (true) {
            if (auto found = fileAt(language, under(folder, name)); !found.empty()) return found;
            for (const auto& sources : language.sourceFolders) {
                auto found = fileAt(language, under(folder, sources + "/" + name));
                if (!found.empty()) return found;
            }
            if (folder.empty()) return {};
            folder = parentOf(folder);
        }
    }

    std::string fileAt(const Language& language, std::string path) const {
        while (path.ends_with('/')) path.pop_back();
        for (const auto& extension : language.extensions) {
            if (files_.contains(path + extension)) return path + extension;
            const std::string package = under(path, language.packageFile + extension);
            if (files_.contains(package)) return package;
        }
        return {};
    }

    /// Dans les langages à paquets, les fichiers d'un dossier partagent leurs fonctions.
    void collectPackages() {
        for (const auto& module : modules_) {
            const std::string& scope = languageFor(module.file.path).packageScope;
            if (scope.empty()) continue;
            const std::string folder = scope == "subtree" ? moduleFolder(module.file.path)
                                                          : parentOf(module.file.path);
            for (const auto& function : module.functions) {
                if (!function.classId.empty()) continue;
                packages_.emplace(folder + "/" + function.name, &function);
            }
        }
    }

    Targets samePackage(const std::string& path, const std::string& name) const {
        Targets found;
        const auto [from, to] = packages_.equal_range(parentOf(path) + "/" + name);
        for (auto it = from; it != to; ++it) found.push_back(it->second);
        return found;
    }

    /// Fonctions que les modules qui contiennent `path` lui laissent voir.
    Targets inherited(const std::string& path, const std::string& name) const {
        Targets found;
        for (std::string folder = parentOf(path);; folder = parentOf(folder)) {
            const auto [from, to] = packages_.equal_range(folder + "/" + name);
            for (auto it = from; it != to; ++it) found.push_back(it->second);
            if (!found.empty() || folder.empty()) return found;
        }
    }

    static const Language& languageFor(const std::string& path) {
        return *generic::languageOf(fromUtf8(path));
    }

    /// `paquet.Classe` : le fichier dont le chemin finit ainsi.
    std::string bySuffix(const Language& language, std::string name) const {
        std::ranges::replace(name, '.', '/');
        for (const auto& extension : language.extensions) {
            const std::string wanted = name + extension;
            for (const auto& [path, index] : files_) {
                if (path == wanted || path.ends_with("/" + wanted)) return path;
            }
        }
        return {};
    }

    void resolveIncludes(web::Module& module) const {
        const Language& language = languageFor(module.file.path);
        for (auto& include : module.file.includes) {
            if (language.resolve == "suffix") {
                include.target = bySuffix(language, include.spelling);
                include.system = include.target.empty();
                continue;
            }
            include.target = find(module.file.path, include.spelling);
            const bool relative = include.spelling.starts_with('.');
            include.system = include.target.empty() && !relative;  // Bibliothèque installée.
            include.resolved = !include.target.empty() || !relative;
        }
    }

    /// Ce qu'un module importe pour qu'un autre le lui prenne n'est pas inutile.
    void markReexports(const web::Module& importer) {
        for (std::size_t i = 0; i < importer.file.includes.size(); ++i) {
            const auto it = files_.find(importer.file.includes[i].target);
            if (it == files_.end()) continue;
            web::Module& source = modules_[it->second];
            const auto& names = importer.bindings[i];
            // « from m import * » prend tout ; « import m » puis « m.x », l'attribut x.
            std::set<std::string> wanted;
            bool whole = names.empty();
            for (const auto& local : names) {
                const auto binding = importer.imports.find(local);
                if (binding == importer.imports.end()) continue;
                if (binding->second.imported == "*") {
                    wanted.insert(importer.attributes.begin(), importer.attributes.end());
                } else {
                    wanted.insert(binding->second.imported);
                }
            }
            for (std::size_t k = 0; k < source.file.includes.size(); ++k) {
                const bool taken = std::ranges::any_of(source.bindings[k], [&](const auto& name) {
                    return whole || wanted.contains(name);
                });
                if (taken) source.file.includes[k].used = true;
            }
        }
    }

    const web::Module* moduleNamed(const std::string& from, const std::string& name) const {
        const auto it = files_.find(find(from, name));
        return it == files_.end() ? nullptr : &modules_[it->second];
    }

    static Targets topFunctions(const web::Module* module, const std::string& name) {
        Targets found;
        if (module == nullptr) return found;
        for (const auto& function : module->functions) {
            if (function.classId.empty() && function.name == name) found.push_back(&function);
        }
        return found;
    }

    /// Fonctions désignées par un nom importé : « f() » ou « module.f() ».
    Targets imported(const web::Module& module, const web::Binding& binding,
                     const web::Reference& reference) const {
        const std::string& from = module.file.path;
        const bool whole = binding.imported == "*";
        if (reference.object.empty()) {
            if (whole) return {};
            return topFunctions(moduleNamed(from, binding.specifier), binding.imported);
        }
        // « from paquet import module » apporte un module, comme « import module ».
        std::string name = binding.specifier;
        if (!whole) name += (name.ends_with('.') ? "" : ".") + binding.imported;
        return topFunctions(moduleNamed(from, name), reference.name);
    }

    Targets targets(const web::Module& module, const FunctionInfo* caller,
                    const web::Reference& reference) const {
        Targets found;
        const std::string& name = reference.object.empty() ? reference.name : reference.object;
        if (const auto binding = module.imports.find(name); binding != module.imports.end()) {
            return imported(module, binding->second, reference);
        }
        const Language& language = *generic::languageOf(fromUtf8(module.file.path));
        const bool onSelf = language.self.contains(reference.object);
        if (!reference.object.empty() && !onSelf) return found;
        if (!onSelf && language.packageScope == "directory") {
            return samePackage(module.file.path, reference.name);
        }
        found = sameFile(caller, reference.name, onSelf);
        if (found.empty() && !onSelf && language.packageScope == "subtree") {
            return inherited(module.file.path, reference.name);
        }
        return found;
    }

    /// Fonctions de ce fichier que désigne ce nom.
    Targets sameFile(const FunctionInfo* caller, const std::string& name, bool onSelf) const {
        Targets found;
        const std::string owner = onSelf && caller != nullptr ? caller->classId : std::string{};
        if (onSelf && owner.empty()) return found;
        const auto [first, last] = local_.equal_range(name);
        for (auto it = first; it != last; ++it) {
            // Une méthode se nomme sans préfixe depuis sa propre classe (Java, C#).
            const bool sibling =
                !onSelf && caller != nullptr && it->second->classId == caller->classId;
            if (it->second->classId == owner || sibling) found.push_back(it->second);
        }
        return found;
    }

    void link(web::Module& module) {
        local_.clear();
        for (const auto& function : module.functions) local_.emplace(function.name, &function);
        web::linkReferences(
            module,
            [&](const FunctionInfo* caller, const web::Reference& reference) {
                return targets(module, caller, reference);
            },
            [](Call& call, const web::Reference& reference, const FunctionInfo& target) {
                call.onSelf = !reference.object.empty() && !target.classId.empty();
            });
        for (const auto& [position, name] : module.bases) {
            const auto found = std::ranges::find(module.classes, name, &ClassInfo::name);
            if (found == module.classes.end()) continue;
            module.classes[position].bases.push_back({found->id, found->name, false});
        }
    }

    std::vector<web::Module>& modules_;
    std::unordered_multimap<std::string, const FunctionInfo*> packages_;
    std::unordered_map<std::string, std::size_t> files_;
    std::unordered_multimap<std::string, const FunctionInfo*> local_;
};

/// Dit ce que vaut l'analyse, pour qu'un bon score ne soit pas lu de travers.
std::string levelNote(const std::vector<web::Module>& modules) {
    std::set<std::string> names;
    for (const auto& module : modules) {
        names.insert(generic::languageOf(fromUtf8(module.file.path))->name);
    }
    std::string list;
    for (const auto& name : names) list += (list.empty() ? "" : ", ") + name;
    return list + " : analyse générique (structure et motifs, sans types ni suivi des valeurs)";
}

}  // namespace

std::vector<fs::path> findGenericSources(const fs::path& target, const Config& config) {
    return web::walkSources(target, exclusions(config), isAnalyzable);
}

void parseGenericSources(const std::vector<fs::path>& files, const Config& config, Project& project,
                         std::vector<std::string>& notes) {
    std::vector<web::Module> modules = web::readModules(
        files, fromUtf8(project.root), config.jobs,
        [](const fs::path& file, const std::string& path, const std::string& text) {
            return generic::readFile(*generic::languageOf(file), path, text);
        });
    Linker(modules).run();
    notes.push_back(levelNote(modules));
    web::addModules(modules, project, notes);
}

}  // namespace dragon_eyes
