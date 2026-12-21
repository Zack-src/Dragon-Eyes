// Chargement dynamique des plugins.
#pragma once

#include <filesystem>

#include "analysis/engine.hpp"
#include "report/exporters.hpp"

namespace dragon_eyes {

/// Charge une bibliothèque et ajoute ses règles et exporteurs.
/// Lève std::runtime_error si elle est absente, invalide ou d'une ABI différente.
///
/// Un plugin exécute du code arbitraire : seuls --plugin et le dossier `plugins` voisin de
/// l'exécutable en chargent, jamais la configuration trouvée dans le projet analysé.
void loadPlugin(const std::filesystem::path& file, RuleSet& rules, ExporterSet& exporters);

/// Bibliothèques présentes dans le dossier `plugins` voisin de l'exécutable.
std::vector<std::filesystem::path> installedPlugins();

}  // namespace dragon_eyes
