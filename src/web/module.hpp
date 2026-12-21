// Faits d'un fichier web, avant que les noms soient reliés d'un fichier à l'autre.
#pragma once

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dragon_eyes/model.hpp"
#include "web/api_reader.hpp"
#include "web/fixed.hpp"
#include "web/flow.hpp"
#include "web/routes.hpp"

namespace dragon_eyes::web {

/// Appel ou mention : `name()`, `object.name()`.
struct Reference {
    std::string object;  ///< Vide pour un nom seul.
    std::string name;
    Location location;
    unsigned loopDepth = 0;
    bool call = false;
    bool discarded = false;  ///< Le résultat de l'appel est abandonné.
};

struct Binding {
    std::string specifier;  ///< Module importé, tel qu'écrit.
    std::string imported;   ///< Nom d'origine ; « default » ou « * ».
};

struct Module {
    FileInfo file;
    std::vector<FunctionInfo> functions;
    std::vector<std::vector<Reference>> references;  ///< Par fonction.
    std::vector<Reference> topLevel;
    std::vector<ClassInfo> classes;
    std::vector<std::pair<std::size_t, std::string>> bases;  ///< Classe -> nom hérité.
    std::vector<GlobalInfo> globals;
    std::map<std::string, Binding> imports;      ///< Nom local -> origine.
    std::map<std::string, std::string> exports;  ///< Nom exporté -> nom local.
    std::vector<std::vector<std::string>> bindings;  ///< Par inclusion : noms qu'elle apporte.
    std::set<std::string> types;  ///< Interfaces et alias de types déclarés.
    std::set<std::string> unguarded;  ///< Fonctions async qui laissent sortir leurs erreurs.
    std::vector<FunctionFlow> flows;  ///< Par fonction ; vide pour le moteur générique.
    Proofs proofs;  ///< Ce qui permet de taire une requête faite de textes fixes.
    Routing routing;  ///< Routeurs et routes déclarés.
    ApiFacts api;     ///< Routes servies et requêtes envoyées.
    std::set<std::string> attributes;  ///< Noms lus après un point (moteur générique).
    bool broken = false;                             ///< Erreurs de syntaxe.
};

/// `path` : chemin relatif à la racine du projet.
Module readModule(const std::string& path, std::string_view source);

}  // namespace dragon_eyes::web
