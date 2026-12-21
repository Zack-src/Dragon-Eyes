#include "web/web_parser.hpp"

#include <algorithm>
#include <map>
#include <regex>
#include <set>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "util/files.hpp"
#include "web/api_check.hpp"
#include "web/frontend.hpp"
#include "web/route_check.hpp"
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

/// Un fichier produit par un outil sans le dire dans son nom : des lignes démesurées.
bool isMinified(const fs::path& file) {
    constexpr std::size_t kSmall = 20 * 1024;
    constexpr std::size_t kLongLine = 500;
    const std::string text = readFile(file).value_or("");
    if (text.size() < kSmall) return false;
    const auto lines = static_cast<std::size_t>(std::ranges::count(text, '\n')) + 1;
    return text.size() / lines > kLongLine;
}

bool isAnalyzable(const fs::path& file) {
    const std::string name = lowercase(toUtf8(file.filename()));
    std::error_code error;
    if (!isWebFile(file) || name.ends_with(".d.ts") || name.ends_with(".min.js")) return false;
    return fs::file_size(file, error) <= kMaxFileSize && !error && !isMinified(file);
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

// --- Requêtes faites de textes fixes ---------------------------------------------------

/// Vérifie les preuves qui dépendent de paramètres : tous les appelants connus doivent donner du
/// fixe, et la fonction ne doit être atteinte que par ces appels.
class Fixedness {
public:
    /// `id` : la fonction commençant à cet octet ; les appels et mentions sont ensuite déclarés.
    void declare(std::size_t module, const FunctionInfo& function,
                 const std::vector<std::vector<std::string>>& parameters) {
        ids_[{module, static_cast<unsigned>(function.startOffset)}] = function.id;
        layouts_[function.id] = &parameters;
    }
    void called(const std::string& id, std::size_t module, const web::CallProof& call) {
        calls_[id].emplace_back(module, &call);
    }
    void escaped(const std::string& id) { escaped_.insert(id); }

    bool holds(std::size_t module, const web::Proof& proof) const {
        std::set<std::string> visited;
        return check(module, proof, visited);
    }

private:
    bool check(std::size_t module, const web::Proof& proof,
               std::set<std::string>& visited) const {
        if (proof.unknown) return false;
        return std::ranges::all_of(proof.needs, [&](const web::Need& need) {
            const auto id = ids_.find({module, need.function});
            return id != ids_.end() && allCallers(id->second, need, visited);
        });
    }

    bool allCallers(const std::string& id, const web::Need& need,
                    std::set<std::string>& visited) const {
        const auto sites = calls_.find(id);
        if (escaped_.contains(id) || sites == calls_.end()) return false;
        // Une récursion n'apporte rien de neuf.
        if (!visited.insert(id + "#" + std::to_string(need.parameter) + need.key).second) {
            return true;
        }
        return std::ranges::all_of(sites->second, [&](const auto& site) {
            const auto& [module, call] = site;
            // Non fourni : la valeur par défaut, écrite dans le code.
            if (need.parameter >= call->arguments.size()) return true;
            const web::ArgumentProof& argument = call->arguments[need.parameter];
            if (need.key.empty() || !argument.object) {
                return check(module, argument.whole, visited);
            }
            const auto property = argument.properties.find(need.key);
            return property == argument.properties.end() ||
                   check(module, property->second, visited);
        });
    }

    std::map<std::pair<std::size_t, unsigned>, std::string> ids_;
    std::unordered_map<std::string, const std::vector<std::vector<std::string>>*> layouts_;
    std::unordered_map<std::string,
                       std::vector<std::pair<std::size_t, const web::CallProof*>>>
        calls_;
    std::set<std::string> escaped_;
};

// --- Liaison des noms ------------------------------------------------------------------

using Targets = std::vector<const FunctionInfo*>;

class Linker {
public:
    Linker(std::vector<web::Module>& modules, const Resolver& resolver)
        : modules_(modules), resolver_(resolver) {
        for (auto& module : modules_) {
            unguarded_.insert(module.unguarded.begin(), module.unguarded.end());
            for (std::size_t i = 0; i < module.flows.size(); ++i) {
                layouts_.emplace(module.functions[i].id, &module.flows[i].parameters);
            }
            for (auto& include : module.file.includes) {
                resolver_.resolve(module.file.path, include);
            }
        }
        for (auto& module : modules_) markTypeImports(module);
    }

    void run() {
        for (std::size_t i = 0; i < modules_.size(); ++i) collectProofs(i);
        dropFixedQueries();
        const web::ModuleOf moduleOf = [this](const web::Module& module, const std::string& name) {
            const auto binding = module.imports.find(name);
            if (binding == module.imports.end()) return modules_.size();
            const web::Module* from = source(module, binding->second);
            return from ? static_cast<std::size_t>(from - modules_.data()) : modules_.size();
        };
        web::checkRoutes(modules_, moduleOf);
        web::checkApi(modules_, moduleOf);
        for (auto& module : modules_) {
            local_.clear();
            for (const auto& function : module.functions) local_.emplace(function.name, &function);
            web::linkReferences(
                module,
                [&](const FunctionInfo* caller, const web::Reference& reference) {
                    return targets(module, caller, reference);
                },
                [&](Call& call, const web::Reference& reference, const FunctionInfo& target) {
                    call.onSelf = reference.object == "this";
                    call.discarded = reference.discarded && unguarded_.contains(target.id);
                });
            for (std::size_t i = 0; i < module.flows.size(); ++i) linkFlow(module, i);
            for (const auto& [position, name] : module.bases) {
                if (const ClassInfo* base = findClass(module, name)) {
                    module.classes[position].bases.push_back({base->id, base->name, false});
                }
            }
        }
    }

private:
    /// « import {Ligne} from ... » sans « type » : la cible dit si ce sont des interfaces.
    void markTypeImports(web::Module& module) const {
        for (std::size_t i = 0; i < module.bindings.size(); ++i) {
            Include& include = module.file.includes[i];
            const std::size_t target = resolver_.indexOf(include.target);
            if (target == kNotFound || module.bindings[i].empty()) continue;
            include.typeOnly =
                include.typeOnly ||
                std::ranges::all_of(module.bindings[i], [&](const std::string& name) {
                    const auto binding = module.imports.find(name);
                    return binding != module.imports.end() &&
                           modules_[target].types.contains(binding->second.imported);
                });
        }
    }

    void index(const web::Module& module) {
        local_.clear();
        for (const auto& function : module.functions) local_.emplace(function.name, &function);
    }

    /// Qui appelle quoi, et avec quoi.
    void collectProofs(std::size_t position) {
        const web::Module& module = modules_[position];
        index(module);
        for (std::size_t i = 0; i < module.flows.size(); ++i) {
            fixed_.declare(position, module.functions[i], module.flows[i].parameters);
        }
        for (const web::CallProof& call : module.proofs.calls) {
            const web::Reference reference{call.object, call.name, {}, 0, true, false};
            for (const FunctionInfo* target : targets(module, nullptr, reference)) {
                fixed_.called(target->id, position, call);
            }
        }
        for (const std::string& name : module.proofs.mentions) {
            const web::Reference reference{{}, name, {}, 0, false, false};
            for (const FunctionInfo* target : targets(module, nullptr, reference)) {
                fixed_.escaped(target->id);
            }
        }
    }

    /// Retire le signalement des requêtes dont rien ne peut varier.
    void dropFixedQueries() {
        for (std::size_t i = 0; i < modules_.size(); ++i) {
            web::Module& module = modules_[i];
            for (const web::QueryProof& query : module.proofs.queries) {
                if (!fixed_.holds(i, query.proof)) continue;
                const auto proven = [&](const Fact& fact) {
                    return fact.kind == FactKind::ConcatenatedQuery &&
                           fact.location.line == query.line &&
                           fact.location.column == query.column;
                };
                std::erase_if(module.file.facts, proven);
                for (auto& function : module.functions) std::erase_if(function.facts, proven);
            }
        }
    }

    /// Désigne la cible de chaque appel du flux et range ses arguments selon ses paramètres.
    void linkFlow(web::Module& module, std::size_t index) const {
        FunctionInfo& function = module.functions[index];
        web::FunctionFlow& flow = module.flows[index];
        for (std::size_t i = 0; i < flow.pending.size(); ++i) {
            const web::PendingCall& pending = flow.pending[i];
            const web::Reference reference{pending.object, pending.name, {}, 0, true, false};
            const Targets found = targets(module, &function, reference);
            if (found.empty()) continue;
            const auto layout = layouts_.find(found.front()->id);
            if (layout == layouts_.end()) continue;
            flow.flow.calls[i].calleeId = found.front()->id;
            flow.flow.calls[i].arguments = web::argumentsFor(pending, *layout->second);
        }
        web::settleUnknownCalls(flow);
        function.flow = std::move(flow.flow);
    }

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
            Targets imported =
                exported(*from, namespaced ? reference.name : binding->second.imported);
            // Une fonction locale de même nom ne peut être que déclarée dans un bloc, où elle
            // masque l'import : les deux sont alors tenues pour utilisées.
            if (reference.object.empty()) addLocal(reference.name, imported);
            return imported;
        }
        Targets found;
        if (!reference.object.empty()) return found;
        addLocal(reference.name, found);
        return found;
    }

    void addLocal(const std::string& name, Targets& found) const {
        const auto [first, last] = local_.equal_range(name);
        for (auto it = first; it != last; ++it) {
            if (it->second->classId.empty()) found.push_back(it->second);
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
    Fixedness fixed_;
    std::unordered_map<std::string, const std::vector<std::vector<std::string>>*> layouts_;
};

}  // namespace

std::vector<fs::path> findWebSources(const fs::path& target, const Config& config) {
    return web::walkSources(target, webExclusions(config), isAnalyzable);
}

void parseWebSources(const std::vector<fs::path>& files, const Config& config, Project& project,
                     std::vector<std::string>& notes) {
    const fs::path root = fromUtf8(project.root);
    std::vector<web::Module> modules = web::readModules(
        files, root, config.jobs,
        [](const fs::path&, const std::string& path, const std::string& text) {
            return web::readModule(path, text);
        });
    const Resolver resolver(root, modules);
    Linker(modules, resolver).run();
    web::addModules(modules, project, notes);
}

}  // namespace dragon_eyes
