// Frontal générique : un langage décrit par une fiche, vers le même modèle que le C++.
//
// L'analyse s'arrête à la structure et aux noms : sans types, le graphe est approché.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"
#include "project/config.hpp"

namespace dragon_eyes {

/// Sources des langages à fiche sous `target` (dossier ou fichier).
std::vector<std::filesystem::path> findGenericSources(const std::filesystem::path& target,
                                                      const Config& config);

/// Ajoute au projet les fichiers, fonctions et classes de ces sources. `project.root` doit être
/// renseigné.
void parseGenericSources(const std::vector<std::filesystem::path>& files, const Config& config,
                         Project& project, std::vector<std::string>& notes);

}  // namespace dragon_eyes
