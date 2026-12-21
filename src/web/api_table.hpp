// Les routes que le projet sert, préfixes de montage compris.
#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "web/module.hpp"
#include "web/route_check.hpp"

namespace dragon_eyes::web {

inline constexpr char kAny = '\x01';  ///< Valeur inconnue dans un segment.

using Segments = std::vector<std::string>;
using Key = std::pair<std::size_t, std::string>;  ///< Module et nom.

Segments split(const std::string& path);
/// Le texte d'une adresse, chaque valeur inconnue remplacée par `kAny`.
std::string joined(const UrlParts& parts);
/// Fichier de test ou de bouchons : ni ses routes ni ses requêtes ne comptent.
bool isTest(const std::string& path);

struct Pattern {
    bool anywhere = false;  ///< Préfixe inconnu : seule la fin se compare.
    Segments segments;
    std::string method;
    const ApiRoute* route = nullptr;
};

class RouteTable {
public:
    RouteTable(const std::vector<Module>& modules, const ModuleOf& moduleOf);

    bool empty() const { return patterns_.empty(); }
    /// Module et nom d'origine d'un nom local, à travers un import.
    Key resolve(std::size_t module, const std::string& name) const;
    /// Un texte pris pour une adresse n'est pas une preuve qu'une route existe.
    void consume(std::size_t module, unsigned offset) { consumed_.emplace(module, offset); }
    std::vector<const Pattern*> serving(const Segments& asked) const;
    /// Vrai si une route au préfixe connu commence comme ce chemin.
    bool knownPrefix(const Segments& asked) const;
    /// Vrai sous un préfixe servi par autre chose qu'une route lue.
    bool hidden(const Segments& asked) const;
    /// Vrai si le chemin est peut-être dans la liste d'une route au chemin calculé.
    bool listed(const Segments& asked, bool amongRoutes = false) const;

private:
    const ApiFacts& facts(std::size_t module) const { return modules_[module].api; }
    void collectMounts();
    std::vector<std::string> prefixes(const Key& router, unsigned depth = 0) const;
    bool opaque(std::size_t module, const ApiRoute& route) const;
    void collectRoute(std::size_t module, const ApiRoute& route);

    const std::vector<Module>& modules_;
    const ModuleOf& moduleOf_;
    std::map<Key, std::vector<std::pair<Key, std::string>>> mounts_;
    std::vector<Pattern> patterns_;
    std::vector<Pattern> opaque_;  ///< Préfixes servis par autre chose qu'une route lue.
    bool computed_ = false;        ///< Au moins une route au chemin calculé.
    std::set<std::pair<std::size_t, unsigned>> consumed_;  ///< Textes déjà pris pour adresses.
};

}  // namespace dragon_eyes::web
