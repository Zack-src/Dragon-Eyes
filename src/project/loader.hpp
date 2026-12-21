// Découverte des fichiers et options de compilation d'un projet.
//
// Aucun fichier du projet n'est *exécuté* : ni MSBuild, ni make, ni CMake. Analyser du
// code inconnu reste donc sans danger, au prix d'une interprétation partielle.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "project/config.hpp"

namespace dragon_eyes {

struct TranslationUnit {
    std::filesystem::path file;
    std::vector<std::string> arguments;
};

struct ProjectSources {
    std::string name;
    std::string origin;  ///< Description de la source utilisée (solution, Makefile...).
    std::filesystem::path root;
    std::vector<TranslationUnit> units;
    std::vector<std::filesystem::path> headers;
    std::vector<std::string> notes;  ///< Limites rencontrées, à montrer à l'utilisateur.
};

/// `path` : dossier, .sln, .slnx, .vcxproj, compile_commands.json, Makefile ou source isolée.
/// Lève std::runtime_error si le chemin n'existe pas.
ProjectSources loadProject(const std::filesystem::path& path, const Config& config);

/// Découpe une ligne de commande (guillemets et échappements courants).
std::vector<std::string> splitCommandLine(const std::string& line);

/// Ne garde que les options sûres et utiles à l'analyse, traduites pour clang.
std::vector<std::string> sanitizeArguments(const std::vector<std::string>& command,
                                           const std::filesystem::path& directory);

}  // namespace dragon_eyes
