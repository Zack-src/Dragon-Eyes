// Unicités déclarées par les fichiers .sql du projet. Rien n'est exécuté ni aucune base jointe.
#pragma once

#include <filesystem>

#include "dragon_eyes/model.hpp"
#include "project/config.hpp"

namespace dragon_eyes {

/// Ajoute à `project.uniqueKeys` et à `tableColumns` celles des fichiers .sql sous `target`.
void loadSchema(const std::filesystem::path& target, const Config& config, Project& project);

/// Idem pour le texte d'un seul fichier.
void readSchema(std::string_view sql, Project& project);

}  // namespace dragon_eyes
