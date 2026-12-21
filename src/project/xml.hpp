// Lecteur XML minimal, suffisant pour les fichiers MSBuild (.vcxproj, .props, .slnx).
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dragon_eyes::xml {

struct Element {
    std::string name;
    std::map<std::string, std::string> attributes;
    std::string text;
    std::vector<Element> children;

    std::string attribute(const std::string& key) const {
        const auto it = attributes.find(key);
        return it == attributes.end() ? std::string{} : it->second;
    }
};

/// Retourne l'élément racine (nom vide si le document est inexploitable).
Element parse(std::string_view source);

}  // namespace dragon_eyes::xml
