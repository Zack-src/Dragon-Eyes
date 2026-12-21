// Frontal web : JavaScript, TypeScript et JSX, vers le même modèle que le C++.
//
// Comme pour le C++, rien du projet n'est exécuté : ni npm, ni Vite, ni ses fichiers de
// configuration, dont les alias sont seulement lus.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"
#include "project/config.hpp"

namespace dragon_eyes {

/// Sources web sous `target` (dossier ou fichier), hors dépendances et fichiers produits.
std::vector<std::filesystem::path> findWebSources(const std::filesystem::path& target,
                                                  const Config& config);

/// Ajoute au projet les fichiers, fonctions, classes et globales de ces sources.
/// `project.root` doit être renseigné.
void parseWebSources(const std::vector<std::filesystem::path>& files, const Config& config,
                     Project& project, std::vector<std::string>& notes);

}  // namespace dragon_eyes
