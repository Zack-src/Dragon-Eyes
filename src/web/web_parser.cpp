#include "web/web_parser.hpp"

#include <algorithm>
#include <regex>
#include <set>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "util/files.hpp"
#include "util/parallel.hpp"
#include "web/module.hpp"
#include "web/syntax.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

/// Au-delà, c'est un fichier produit par un outil.
constexpr std::uintmax_t kMaxFileSize = 1024 * 1024;
constexpr std::size_t kNotFound = static_cast<std::size_t>(-1);

std::vector<std::string> webExclusions(const Config& config) {
    // Ces noms désignent des sorties en C++, mais des sources dans un projet web.
    static const std::vector<std::string> sources{"packages", "bin", "obj",     "Debug",
                                                  "Release",  "x64", "external"};
    std::vector<std::string> patterns{"dist", "coverage"};
    for (const auto& pattern : config.exclude) {
        if (std::ranges::find(sources, pattern) == sources.end()) patterns.push_back(pattern);
    }
    return patterns;
}

bool isAnalyzable(const fs::path& file) {
    const std::string name = lowercase(toUtf8(file.filename()));
    std::error_code error;
    if (!isWebFile(file) || name.ends_with(".d.ts") || name.ends_with(".min.js")) return false;
    return fs::file_size(file, error) <= kMaxFileSize && !error;
}

// --- Résolution des modules ------------------------------------------------------------

struct Alias {
    std::string folder;  ///< Dossier de la configuration, relatif à la racine ; « » = racine.
    std::string prefix;
    std::string target;  ///< Relatif à la racine.
};

std::string joined(const std::string& folder, const std::string& path) {
    return toUtf8((fromUtf8(folder) / fromUtf8(path)).lexically_normal());
}

std::string parentOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

/// `compilerOptions.paths` de tsconfig.json ou jsconfig.json.
void readPathAliases(const std::string& folder, const std::string& text,
                     std::vector<Alias>& aliases) {
    static const std::regex trailingComma(",(\\s*[}\\]])");
    const std::string cleaned = std::regex_replace(text, trailingComma, "$1");
    const auto json = nlohmann::json::parse(cleaned, nullptr, false, true);
    if (!json.is_object() || !json.contains("compilerOptions")) return;
    const auto& options = json["compilerOptions"];
    if (!options.is_object() || !options.contains("paths") || !options["paths"].is_object()) return;
    std::string base = ".";
    if (options.contains("baseUrl") && options["baseUrl"].is_string()) base = options["baseUrl"];
    for (const auto& [key, value] : options["paths"].items()) {
        if (!value.is_array() || value.empty() || !value.front().is_string()) continue;
        std::string prefix = key;
        std::string target = value.front();
        if (prefix.ends_with('*')) prefix.pop_back();
        if (target.ends_with('*')) target.pop_back();
        aliases.push_back({folder, prefix, joined(joined(folder, base), target)});
    }
}

std::string unquoted(TSNode node, const std::string& text) {
    const std::string_view raw = web::textOf(node, text);
    return raw.size() < 2 ? std::string{} : std::string(raw.substr(1, raw.size() - 2));
}

/// La dernière chaîne de chemin d'une valeur : path.resolve(__dirname, "src"), new URL(...).
std::string pathIn(TSNode value, const std::string& text) {
    std::string target;
    std::vector<TSNode> pending{value};
    while (!pending.empty()) {
        const TSNode node = pending.back();
        pending.pop_back();
        if (web::typeOf(node) == "string") {
            const std::string found = unquoted(node, text);
            if (target.empty() || found.starts_with('.') || found.starts_with('/')) target = found;
        }
        for (const TSNode child : web::childrenOf(node)) pending.push_back(child);
    }
    while (target.starts_with('/')) target.erase(0, 1);
    return target;
}

/// `resolve.alias` de vite.config : lu dans l'arbre syntaxique, jamais exécuté.
void readViteAliases(const std::string& folder, const std::string& name, const std::string& text,
                     std::vector<Alias>& aliases) {
    const web::Tree tree = web::parse(name, text);
    if (!tree) return;
    std::vector<std::pair<TSNode, bool>> pending{{ts_tree_root_node(tree.get()), false}};
    while (!pending.empty()) {
        const auto [node, inAlias] = pending.back();
        pending.pop_back();
        std::string key;
        if (web::typeOf(node) == "pair") {
            const TSNode written = web::field(node, "key");
            key = web::typeOf(written) == "string" ? unquoted(written, text)
                                                   : std::string(web::textOf(written, text));
        }
        if (inAlias && !key.empty()) {
            const std::string target = pathIn(web::field(node, "value"), text);
            if (!target.empty()) aliases.push_back({folder, key + "/", joined(folder, target)});
            continue;
        }
        for (const TSNode child : web::childrenOf(node)) {
            pending.emplace_back(child, inAlias || key == "alias");
        }
    }
}

std::vector<Alias> findAliases(const fs::path& root, const std::vector<std::string>& files) {
    std::set<std::string> folders{""};
    for (const auto& file : files) {
        for (std::string folder = parentOf(file); !folder.empty(); folder = parentOf(folder)) {
            folders.insert(folder);
        }
    }
    std::vector<Alias> aliases;
    for (const auto& folder : folders) {
        const fs::path base = root / fromUtf8(folder);
        for (const char* name : {"tsconfig.json", "tsconfig.app.json", "jsconfig.json"}) {
            if (const auto text = readFile(base / name)) readPathAliases(folder, *text, aliases);
        }
        for (const char* name : {"vite.config.js", "vite.config.ts", "vite.config.mjs"}) {
            if (const auto text = readFile(base / name)) {
                readViteAliases(folder, name, *text, aliases);
            }
        }
    }
    return aliases;
}

class Resolver {
public:
    Resolver(const fs::path& root, const std::vector<web::Module>& modules) : root_(root) {
        std::vector<std::string> paths;
        paths.reserve(modules.size());
        for (std::size_t i = 0; i < modules.size(); ++i) {
            files_.emplace(modules[i].file.path, i);
            paths.push_back(modules[i].file.path);
        }
        aliases_ = findAliases(root, paths);
    }

    std::size_t indexOf(const std::string& path) const {
        const auto it = files_.find(path);
        return it == files_.end() ? kNotFound : it->second;
    }

    void resolve(const std::string& from, Include& include) const {
        std::string specifier = include.spelling;
        specifier.erase(std::min(specifier.find('?'), specifier.size()));  // « ./a.svg?raw »
        std::string path;
        if (specifier.starts_with('.')) {
            path = joined(parentOf(from), specifier);
        } else if (const Alias* alias = aliasFor(from, specifier)) {
            path = joined(alias->target, specifier.substr(alias->prefix.size()));
        } else {
            include.system = true;  // Paquet installé, ou chemin servi par l'outil de build.
            return;
        }
        while (path.ends_with('/')) path.pop_back();
        include.target = find(path);
        std::error_code error;
        include.resolved =
            !include.target.empty() || fs::is_regular_file(root_ / fromUtf8(path), error);
    }

private:
    const Alias* aliasFor(const std::string& from, const std::string& specifier) const {
        const Alias* best = nullptr;
        for (const Alias& alias : aliases_) {
            const bool applies = alias.folder.empty() || from.starts_with(alias.folder + "/");
            if (!applies || alias.prefix.empty() || !specifier.starts_with(alias.prefix)) continue;
            if (best == nullptr || alias.folder.size() > best->folder.size()) best = &alias;
        }
        return best;
    }

    std::string find(const std::string& path) const {
        if (files_.contains(path)) return path;
        static constexpr const char* extensions[] = {".ts",  ".tsx", ".js",  ".jsx",
                                                     ".mjs", ".cjs", ".mts", ".cts"};
        // TypeScript en modules ES : « ./x.js » désigne le fichier x.ts.
        std::vector<std::string> stems{path};
        if (path.ends_with(".js") || path.ends_with(".jsx")) {
            stems.push_back(path.substr(0, path.rfind('.')));
        }
        stems.push_back(path == "." ? "index" : path + "/index");
        for (const auto& stem : stems) {
            for (const char* extension : extensions) {
                if (files_.contains(stem + extension)) return stem + extension;
            }
        }
        return {};
    }

    fs::path root_;
    std::unordered_map<std::string, std::size_t> files_;
    std::vector<Alias> aliases_;
};

// --- Liaison des noms ------------------------------------------------------------------

using Targets = std::vector<const FunctionInfo*>;

class Linker {
public:
    Linker(std::vector<web::Module>& modules, const Resolver& resolver)
        : modules_(modules), resolver_(resolver) {
        for (auto& module : modules_) {
            unguarded_.insert(module.unguarded.begin(), module.unguarded.end());
            for (auto& include : module.file.includes) {
                resolver_.resolve(module.file.path, include);
            }
        }
    }

    void run() {
        for (auto& module : modules_) {
            local_.clear();
            for (const auto& function : module.functions) local_.emplace(function.name, &function);
            for (std::size_t i = 0; i < module.functions.size(); ++i) {
                link(module, module.functions[i], module.references[i]);
            }
            for (const auto& reference : module.topLevel) {
                for (const auto* target : targets(module, nullptr, reference)) {
                    module.file.references.push_back(target->id);
                }
            }
            for (const auto& [position, name] : module.bases) {
                if (const ClassInfo* base = findClass(module, name)) {
                    module.classes[position].bases.push_back({base->id, base->name, false});
                }
            }
        }
    }

private:
    /// Module d'où vient le nom local, ou nul.
    const web::Module* source(const web::Module& module, const web::Binding& binding) const {
        for (const auto& include : module.file.includes) {
            if (include.spelling != binding.specifier) continue;
            const std::size_t index = resolver_.indexOf(include.target);
            if (index != kNotFound) return &modules_[index];
        }
        return nullptr;
    }

    static Targets exported(const web::Module& module, const std::string& name) {
        const auto entry = module.exports.find(name);
        const std::string& local = entry == module.exports.end() ? name : entry->second;
        for (const auto& function : module.functions) {
            if (function.classId.empty() && function.name == local) return {&function};
        }
        return {};
    }

    static Targets methods(const web::Module& module, const FunctionInfo* caller,
                           const std::string& name) {
        Targets found;
        if (caller == nullptr || caller->classId.empty()) return found;
        for (const auto& function : module.functions) {
            if (function.classId == caller->classId && function.name == name) {
                found.push_back(&function);
            }
        }
        return found;
    }

    Targets targets(const web::Module& module, const FunctionInfo* caller,
                    const web::Reference& reference) const {
        if (reference.object == "this") return methods(module, caller, reference.name);
        const std::string& name = reference.object.empty() ? reference.name : reference.object;
        if (const auto binding = module.imports.find(name); binding != module.imports.end()) {
            const web::Module* from = source(module, binding->second);
            const bool namespaced = binding->second.imported == "*";
            // « f() » pour un nom importé, « m.f() » pour un module importé en entier.
            if (from == nullptr || namespaced == reference.object.empty()) return {};
            return exported(*from, namespaced ? reference.name : binding->second.imported);
        }
        Targets found;
        if (!reference.object.empty()) return found;
        const auto [first, last] = local_.equal_range(reference.name);
        for (auto it = first; it != last; ++it) {
            if (it->second->classId.empty()) found.push_back(it->second);
        }
        return found;
    }

    void link(const web::Module& module, FunctionInfo& function,
              const std::vector<web::Reference>& references) const {
        for (const auto& reference : references) {
            for (const FunctionInfo* target : targets(module, &function, reference)) {
                if (target->id == function.id && !reference.call) continue;
                function.references.push_back(target->id);
                if (!reference.call) continue;
                Call call;
                call.calleeId = target->id;
                call.calleeName = target->qualifiedName;
                call.location = reference.location;
                call.loopDepth = reference.loopDepth;
                call.onSelf = reference.object == "this";
                call.discarded = reference.discarded && unguarded_.contains(target->id);
                function.calls.push_back(std::move(call));
            }
        }
    }

    const ClassInfo* findClass(const web::Module& module, const std::string& name) const {
        const web::Module* from = &module;
        std::string local = name;
        if (const auto binding = module.imports.find(name); binding != module.imports.end()) {
            from = source(module, binding->second);
            if (from == nullptr) return nullptr;
            local = binding->second.imported;
            if (const auto entry = from->exports.find(local); entry != from->exports.end()) {
                local = entry->second;
            }
        }
        const auto it = std::ranges::find(from->classes, local, &ClassInfo::name);
        return it == from->classes.end() ? nullptr : &*it;
    }

    std::vector<web::Module>& modules_;
    const Resolver& resolver_;
    std::unordered_multimap<std::string, const FunctionInfo*> local_;
    std::set<std::string> unguarded_;
};

template <typename T>
void append(std::vector<T>& to, std::vector<T>& from) {
    std::ranges::move(from, std::back_inserter(to));
}

}  // namespace

std::vector<fs::path> findWebSources(const fs::path& target, const Config& config) {
    std::vector<fs::path> found;
    std::error_code error;
    if (!fs::is_directory(target, error)) {
        if (isWebFile(target) && fs::is_regular_file(target, error)) found.push_back(target);
        return found;
    }
    const std::vector<std::string> exclude = webExclusions(config);
    fs::recursive_directory_iterator it(target, fs::directory_options::skip_permission_denied,
                                        error);
    for (const fs::recursive_directory_iterator end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (isExcluded(exclude, toUtf8(it->path().lexically_relative(target)))) {
            if (it->is_directory(ignored)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ignored) && isAnalyzable(it->path())) found.push_back(it->path());
    }
    std::ranges::sort(found);
    return found;
}

void parseWebSources(const std::vector<fs::path>& files, const Config& config, Project& project,
                     std::vector<std::string>& notes) {
    const fs::path root = fromUtf8(project.root);
    std::vector<web::Module> modules(files.size());
    parallelFor(files.size(), config.jobs, [&](std::size_t i) {
        std::string path = relativeTo(root, files[i]);
        if (path.empty()) path = toUtf8(files[i]);
        modules[i] = web::readModule(path, readFile(files[i]).value_or(""));
    });

    const Resolver resolver(root, modules);
    Linker(modules, resolver).run();

    std::size_t broken = 0;
    std::string example;
    for (auto& module : modules) {
        if (module.broken && broken++ == 0) example = module.file.path;
        project.files.push_back(std::move(module.file));
        append(project.functions, module.functions);
        append(project.classes, module.classes);
        append(project.globals, module.globals);
    }
    project.units += modules.size();
    project.incompleteUnits += broken;
    if (broken > 0) {
        notes.push_back(std::to_string(broken) +
                        " fichier(s) web lus partiellement (syntaxe), par exemple " + example);
    }
}

}  // namespace dragon_eyes
