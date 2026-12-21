// Historique Git du projet, pour la vue chronologique.
#pragma once

#include <filesystem>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

/// Derniers commits touchant `root`. Vide hors dépôt Git ou si git est absent.
std::vector<Commit> readHistory(const std::filesystem::path& root, unsigned maxCommits);

}  // namespace dragon_eyes
