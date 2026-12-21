// Fiche d'un langage analysé par le moteur générique : quels nœuds de sa grammaire tree-sitter
// sont des fonctions, des branches, des appels... Voir resources/languages/.
#pragma once

#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include <tree_sitter/api.h>

namespace dragon_eyes::generic {

using Types = std::set<std::string, std::less<>>;

struct ImportForm {
    std::string node;
    std::string module;  ///< Champ du module ; vide : chaque nom importé est un module.
};

struct Language {
    const TSLanguage* grammar = nullptr;
    std::string name;
    std::vector<std::string> extensions;
    std::vector<std::string> exclude;

    Types functions, anonymous, classes, decorated;
    std::string bases;
    Types self;
    std::string memberNode, memberObject, memberName;

    Types branches, loops, flatBranches, ternaries, elses, cases, logical, noop, comments, strings;
    std::string catchClause;

    std::string callNode, callee, arguments;

    std::vector<ImportForm> imports;
    std::string importedName, aliasedName, packageFile;
    std::vector<std::string> sourceFolders;
    std::string privatePrefix;
    std::string keepImport;  ///< Commentaire qui déclare un import voulu.
    Types guards;            ///< Un import placé là teste une disponibilité.

    Types dynamicCode, shell, query;
    std::string shellPrefix, shellArgument, interpolation, concatenation, format;
};

/// Langage du fichier d'après son extension, ou nul.
const Language* languageOf(const std::filesystem::path& file);

const std::vector<Language>& languages();

}  // namespace dragon_eyes::generic
