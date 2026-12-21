// Lecture des options de la ligne de commande.
#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "graph/graph.hpp"

namespace dragon_eyes {

/// Erreur de saisie : affichée avec un renvoi vers l'aide.
class UsageError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Options {
    std::string command;
    std::string path;  ///< Vide si absent.
    std::string configFile;
    std::string format;
    std::string output;
    std::vector<std::string> plugins;
    std::vector<std::string> exclude;
    std::vector<std::string> includes;
    std::vector<std::string> defines;
    std::string standard;
    std::string configuration;
    std::string platform;
    std::optional<Severity> minSeverity;
    std::optional<Severity> failOn;
    std::optional<unsigned> jobs;
    bool deep = false;
    bool headerCost = false;
    bool quiet = false;
    bool noOpen = false;
    bool noCache = false;
    bool noBaseline = false;
    std::optional<std::string> diff;  ///< Référence Git de `scan --diff`.
    std::string project;  ///< Sources du programme exécuté par profile ou sanitize.
    std::vector<std::string> programArguments;
    unsigned duration = 0;
    bool noAllocations = false;
    GraphOptions graph;
};

/// Lève UsageError sur une option inconnue ou incomplète.
Options parseOptions(const std::vector<std::string>& arguments);

}  // namespace dragon_eyes
