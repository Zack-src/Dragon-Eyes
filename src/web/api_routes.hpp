// Reconnaît les routes et les use() d'Express, et les champs que chacune lit.
#pragma once

#include <set>
#include <string>
#include <vector>

#include "web/api_values.hpp"

namespace dragon_eyes::web {

/// Remplit les routes de `facts` au fil d'un fichier.
class RouteReader {
public:
    RouteReader(const Values& values, ApiFacts& facts) : values_(values), facts_(facts) {}

    /// Imports : ce qui vient d'ailleurs peut être une application.
    void declare(TSNode node);
    /// Vrai si l'appel déclare une route : « app.get(chemin, ..., gestionnaire) ».
    bool read(const std::string& object, const std::string& method,
              const std::vector<TSNode>& arguments);

private:
    bool declared(const std::string& name) const;
    bool accepts(const std::string& object, const std::vector<TSNode>& arguments) const;
    bool fallback(TSNode path, TSNode handler) const;
    bool answers(TSNode handler) const;
    ApiRoute& add(const std::string& object, const std::string& method, TSNode path);
    void use(const std::string& object, const std::vector<TSNode>& arguments);
    std::optional<std::set<std::string>> destructured(TSNode pattern) const;
    std::optional<std::set<std::string>> taken(TSNode node) const;
    std::optional<std::set<std::string>> readsOf(TSNode handler) const;

    const Values& values_;
    ApiFacts& facts_;
    std::set<std::string> imported_;
    bool express_ = false;  ///< Le fichier importe Express.
};

}  // namespace dragon_eyes::web
