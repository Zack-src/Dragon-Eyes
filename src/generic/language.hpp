// Fiche d'un langage analysé par le moteur générique : quels nœuds de sa grammaire tree-sitter
// sont des fonctions, des branches, des appels... Voir resources/languages/.
#pragma once

#include <cstddef>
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

/// `objet.nom`.
struct MemberForm {
    std::string node, object, name;
};

/// Un appel désigne sa cible par une expression (`callee`), ou par un nom et un objet.
struct CallForm {
    std::string node, callee, object, name, arguments;
};

/// Ce qui prouve qu'aucun autre fichier n'appelle une fonction.
struct Privacy {
    std::string kind;    ///< prefix, lowercase, modifier, unexported ; vide : rien n'est privé.
    std::string prefix;  ///< Pour « prefix ».
    std::string word;    ///< Mot du modificateur, ou nœud dont l'absence rend privé.
    std::string unless;  ///< Modificateur de classe qui annule la preuve (« partial »).
};

struct Language {
    const TSLanguage* grammar = nullptr;
    std::string name;
    std::vector<std::string> extensions;
    std::vector<std::string> exclude;

    Types functions, methods, anonymous, classes, decorated, annotations;
    std::vector<std::string> classNames;  ///< Champs où lire le nom d'une classe.
    std::string bases;
    Types identifiers, variables, self;
    Types groupedParameters;  ///< « a, b int » : un nœud pour plusieurs paramètres.
    std::vector<MemberForm> members;

    Types branches, loops, flatBranches, ternaries, elses, cases, switches, logical,
        logicalOperators, noop, comments, strings;
    std::string catchClause;

    std::vector<CallForm> calls;

    std::vector<ImportForm> imports;
    std::string resolve;  ///< dotted (« a.b », « ..c ») ou suffix (« paquet.Classe »).
    std::string importedName, aliasedName, packageFile;
    std::vector<std::string> sourceFolders;
    std::string keepImport;  ///< Commentaire qui déclare un import voulu.
    Types guards;            ///< Un import placé là teste une disponibilité.

    Privacy privacy;
    std::string packageScope;  ///< « directory » : les fichiers d'un dossier se voient.
    std::string ignoredPrefix;  ///< Nom qui dit « inutilisé exprès ».
    Types entryNames;          ///< Appelées par le langage lui-même.
    bool stringReferences = false;  ///< Une chaîne peut désigner une fonction.

    Types dynamicCode, shell, query, interpolation, formats;
    std::string shellPrefix, shellArgument, concatenation;
};

/// Fiche embarquée, avec sa grammaire. La table est produite par CMake.
struct Sheet {
    const unsigned char* data;
    const std::size_t* size;
    const TSLanguage* (*grammar)();
};

std::vector<Sheet> embeddedSheets();

/// Langage du fichier d'après son extension, ou nul.
const Language* languageOf(const std::filesystem::path& file);

const std::vector<Language>& languages();

}  // namespace dragon_eyes::generic
