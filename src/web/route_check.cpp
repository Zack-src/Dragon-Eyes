#include "web/route_check.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <regex>
#include <set>

namespace dragon_eyes::web {

namespace {

using Router = std::pair<std::size_t, std::string>;  ///< Module et variable.

struct Mount {
    Router parent;
    std::size_t step = 0;
};

bool covers(const RouterStep& use, const std::string& path) {
    return use.paths.empty() || std::ranges::any_of(use.paths, [&](const std::string& prefix) {
               return path == prefix || path.starts_with(prefix + "/");
           });
}

class Inventory {
public:
    Inventory(std::vector<Module>& modules, const ModuleOf& moduleOf)
        : modules_(modules), moduleOf_(moduleOf) {
        for (std::size_t i = 0; i < modules.size(); ++i) collectMounts(i);
    }

    void run() {
        // Sans aucune protection nulle part, l'absence sur une route ne dit rien.
        bool guarded = false;
        for (std::size_t i = 0; i < modules_.size(); ++i) {
            guarded |= std::ranges::any_of(modules_[i].routing.steps, [&](const RouterStep& step) {
                return step.protection.guard || refuses(i, step);
            });
        }
        for (std::size_t i = 0; i < modules_.size(); ++i) {
            const auto& steps = modules_[i].routing.steps;
            for (std::size_t k = 0; k < steps.size(); ++k) {
                if (!steps[k].method.empty()) judge(i, k, guarded);
            }
        }
    }

private:
    /// Routeur que désigne un nom : local, ou exporté par le module importé.
    std::optional<Router> routerNamed(std::size_t from, const std::string& name) const {
        const Module& module = modules_[from];
        if (module.routing.routers.contains(name)) return Router{from, name};
        const std::size_t target = moduleOf_(module, name);
        if (target >= modules_.size()) return std::nullopt;
        const auto exported = modules_[target].exports.find("default");
        const auto binding = module.imports.find(name);
        const std::string local =
            binding != module.imports.end() && binding->second.imported != "default"
                ? binding->second.imported
                : (exported == modules_[target].exports.end() ? "" : exported->second);
        if (!modules_[target].routing.routers.contains(local)) return std::nullopt;
        return Router{target, local};
    }

    void collectMounts(std::size_t module) {
        const auto& steps = modules_[module].routing.steps;
        for (std::size_t k = 0; k < steps.size(); ++k) {
            if (!steps[k].method.empty()) continue;
            for (const auto& name : steps[k].mounted) {
                const auto parent = routerNamed(module, steps[k].router);
                if (const auto child = routerNamed(module, name); child && parent) {
                    mounts_.try_emplace(*child, Mount{{module, steps[k].router}, k});
                }
            }
        }
    }

    /// Vrai si un intermédiaire importé répond « non autorisé », quel que soit son nom.
    bool refuses(std::size_t from, const RouterStep& route) const {
        return std::ranges::any_of(route.mounted, [&](const std::string& name) {
            const std::size_t target = moduleOf_(modules_[from], name);
            const auto binding = modules_[from].imports.find(name);
            return target < modules_.size() && binding != modules_[from].imports.end() &&
                   modules_[target].routing.refusers.contains(binding->second.imported);
        });
    }

    /// Ce que les use() du routeur, avant le pas `before`, ajoutent pour ce chemin.
    Protection used(const Router& router, std::size_t before, const std::string& path) const {
        Protection protection;
        const auto& steps = modules_[router.first].routing.steps;
        for (std::size_t k = 0; k < before; ++k) {
            if (steps[k].router == router.second && steps[k].method.empty() &&
                covers(steps[k], path)) {
                protection.add(steps[k].protection);
            }
        }
        return protection;
    }

    /// Ajoute ce qu'héritent les routes de ce routeur ; faux s'il n'est monté nulle part connu.
    bool inherit(Router router, Protection& protection) const {
        std::set<Router> seen;
        while (seen.insert(router).second) {
            if (modules_[router.first].routing.applications.contains(router.second)) return true;
            const auto mount = mounts_.find(router);
            if (mount == mounts_.end()) return false;
            const auto& step = modules_[mount->second.parent.first].routing.steps[mount->second.step];
            // Le use() qui monte porte lui-même des protections : « use(requireAdmin, ...) ».
            protection.add(step.protection);
            protection.add(used(mount->second.parent, mount->second.step,
                                step.paths.empty() ? "" : step.paths.front()));
            router = mount->second.parent;
        }
        return false;
    }

    /// Connexion limitée, mais rien ne compte les essais visant un même compte.
    static bool sharedLimit(const RouterStep& route, const Protection& protection) {
        static const std::regex login("log-?in|sign-?in", std::regex::icase);
        return protection.limiter && !protection.perAccount && !route.countsAttempts &&
               std::regex_search(route.paths.front(), login);
    }

    /// Les protections de la route et des use() qui la précèdent, ici et chez son routeur.
    Protection received(std::size_t module, std::size_t position, const Router& router) const {
        const RouterStep& route = modules_[module].routing.steps[position];
        const std::string& path = route.paths.front();
        Protection protection = route.protection;
        protection.add(used({module, route.router}, position, path));
        if (router.first != module) {
            protection.add(used(router, modules_[router.first].routing.steps.size(), path));
        }
        protection.guard |= refuses(module, route);
        return protection;
    }

    /// Derrière un contrôle d'accès, ce n'est plus une porte d'entrée.
    static bool unlimited(const RouterStep& route, const Protection& protection) {
        return !route.inert && !protection.guard && !protection.limiter;
    }

    void judge(std::size_t module, std::size_t position, bool guarded) {
        const RouterStep& route = modules_[module].routing.steps[position];
        const auto named = routerNamed(module, route.router);
        if (!named) return;  // Une bibliothèque importée, pas une application.
        const Router& router = *named;
        const std::string& path = route.paths.front();
        Protection protection = received(module, position, router);
        // Un montage inconnu peut apporter n'importe quoi : mieux vaut se taire.
        if (!inherit(router, protection)) return;

        static const std::regex entry("log-?in|sign-?in|register|sign-?up|reset|forgot",
                                      std::regex::icase);
        static const std::regex open("log-?out|sign-?out|webhook|callback|health",
                                     std::regex::icase);
        const bool writes = route.method != "get";
        const bool entrance = std::regex_search(path, entry);
        const std::string label = route.method + " " + path;
        if (writes && guarded && !protection.guard && !entrance &&
            !std::regex_search(path, open)) {
            report(module, route, FactKind::OpenRoute, label);
        }
        if (writes && entrance && unlimited(route, protection)) {
            report(module, route, FactKind::UnlimitedRoute, label);
        }
        if (writes && sharedLimit(route, protection)) {
            report(module, route, FactKind::SharedLoginLimit, label);
        }
        if (route.readsBody && !protection.validator) {
            report(module, route, FactKind::UnvalidatedRoute, label);
        }
    }

    void report(std::size_t module, const RouterStep& route, FactKind kind,
                const std::string& label) {
        FileInfo& file = modules_[module].file;
        file.facts.push_back({kind, {file.path, route.line, route.column}, label, 0});
    }

    std::vector<Module>& modules_;
    const ModuleOf& moduleOf_;
    std::map<Router, Mount> mounts_;
};

}  // namespace

void checkRoutes(std::vector<Module>& modules, const ModuleOf& moduleOf) {
    Inventory(modules, moduleOf).run();
}

}  // namespace dragon_eyes::web
