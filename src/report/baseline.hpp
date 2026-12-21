// Référence de départ : problèmes déjà présents, à ne plus signaler comme nouveaux.
#pragma once

#include <filesystem>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

/// Emplacement de la référence d'un projet, à conserver dans son dépôt.
std::filesystem::path baselinePath(const Project& project);

/// Enregistre les problèmes actuels. Faux si le fichier ne peut pas être écrit.
bool writeBaseline(const Project& project);

/// Marque `known` les problèmes de la référence, si elle existe. Un problème est reconnu à sa
/// règle, à son fichier et au texte de sa ligne : déplacer du code ne le rend pas nouveau.
/// Lève std::runtime_error si la référence est illisible.
void applyBaseline(Project& project);

}  // namespace dragon_eyes
