// Configuration d'une analyse : fichier `dragon-eyes.json`, complété par la CLI.
#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

struct RuleSettings {
    bool enabled = true;
    std::optional<Severity> severity;
    std::map<std::string, double> numbers;
};

struct Config {
    std::vector<std::string> exclude{".*",          "build*",          "out",      "x64",
                                     "Debug",       "Release",         "bin",      "obj",
                                     "packages",    "vcpkg_installed", "_deps",    "third_party",
                                     "thirdparty",  "3rdparty",        "external", "vendor",
                                     "node_modules"};
    std::vector<std::string> includes;  ///< Dossiers absolus ajoutés à chaque unité.
    std::vector<std::string> defines;
    std::string standard;  ///< Ex. "c++20" ; vide = celui du projet.
    std::string configuration = "Debug";
    std::string platform = "x64";
    Severity minSeverity = Severity::Info;
    std::map<std::string, RuleSettings> rules;
    std::vector<LayerRule> layers;
    unsigned jobs = 0;  ///< 0 = nombre de cœurs.
    bool deep = false;  ///< Lance aussi l'analyseur statique de clang.
    unsigned maxCommits = 300;

    const RuleSettings* rule(const std::string& id) const;
};

/// Complète `config` avec un fichier JSON. Lève std::runtime_error si invalide.
void loadConfigFile(const std::filesystem::path& file, Config& config);

std::optional<Severity> parseSeverity(const std::string& text);

}  // namespace dragon_eyes
