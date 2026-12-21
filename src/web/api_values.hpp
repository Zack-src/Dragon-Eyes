// Lit les valeurs d'un appel : adresses, objets d'options, paramètres.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "web/api_reader.hpp"

namespace dragon_eyes::web {

bool isFunction(TSNode node);
bool isVerb(const std::string& name);
/// Enfants nommés, commentaires exclus.
std::vector<TSNode> named(TSNode node);
/// Retire les parenthèses et les annotations de type, qui ne changent pas la valeur.
TSNode unwrapped(TSNode node);
/// Un morceau écrit commence par « / », ou un paramètre apporte le chemin.
bool isPathLike(const UrlParts& parts);

class Values {
public:
    explicit Values(std::string_view source) : source_(source) {}

    std::string text(TSNode node) const;
    /// Retient une constante, pour la remplacer par sa valeur.
    void remember(const std::string& name, TSNode value);
    UrlParts url(TSNode node, unsigned depth = 0) const;
    std::vector<std::string> parametersOf(TSNode function) const;
    std::string nameOf(TSNode function) const;
    /// `function` reçoit le nom de la fonction dont un paramètre est employé.
    ApiArg argument(TSNode node, std::string& function) const;

private:
    std::pair<std::string, int> parameter(TSNode node) const;
    UrlParts templated(TSNode node, unsigned depth) const;
    UrlParts identified(TSNode node, unsigned depth) const;
    std::optional<std::set<std::string>> keysOf(TSNode object) const;
    ApiBody body(TSNode value) const;
    void option(TSNode entry, ApiArg& arg, std::string& function) const;
    void spread(TSNode value, ApiArg& arg, std::string& function) const;

    std::string_view source_;
    std::map<std::string, TSNode> constants_;
};

}  // namespace dragon_eyes::web
