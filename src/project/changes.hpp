// Ce qui a changé depuis une référence Git, pour `scan --diff`.
#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

/// Première et dernière lignes touchées d'un fichier.
using LineRange = std::pair<unsigned, unsigned>;

/// Fichiers modifiés, relatifs à la racine du projet. Sans lignes, tout le fichier est nouveau.
using Changes = std::map<std::string, std::vector<LineRange>>;

/// Identifiant du commit que désigne `reference` dans le dépôt de `folder`. Lève
/// std::runtime_error hors d'un dépôt Git, sans git ou si la référence n'existe pas.
std::string resolveReference(const std::filesystem::path& folder, const std::string& reference);

/// Différences entre `commit` (rendu par resolveReference) et les fichiers de travail sous `root`,
/// fichiers non suivis et non ignorés compris.
Changes readChanges(const std::filesystem::path& root, const std::string& commit);

/// Retire les problèmes qui ne concernent pas les changements et retourne leur nombre. Reste
/// visible ce qui, dans un fichier modifié, n'est pas à l'intérieur d'une fonction intacte, ou
/// dont le message renvoie à un tel endroit.
std::size_t keepChanged(Project& project, const Changes& changes);

}  // namespace dragon_eyes
