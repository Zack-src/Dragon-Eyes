// Analyse de toutes les unités d'un projet, en parallèle, puis fusion dans le modèle.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"
#include "project/loader.hpp"

namespace dragon_eyes {

/// Appelé à chaque unité terminée ; jamais depuis deux fils à la fois.
using Progress = std::function<void(std::size_t done, std::size_t total, const std::string& file)>;

/// Remplit fichiers, fonctions, classes, globales et diagnostics de compilation.
/// Les limites rencontrées (inclusions manquantes, échecs) sont ajoutées à `notes`.
Project parseProject(const ProjectSources& sources, const Config& config,
                     std::vector<std::string>& notes, const Progress& progress = {});

/// Analyse par exécution symbolique (fuites, pointeurs nuls) via `clang --analyze`.
void runDeepAnalysis(const ProjectSources& sources, const Config& config, Project& project,
                     std::vector<std::string>& notes, const Progress& progress = {});

/// Temps de lecture de chaque en-tête, mesuré par clang (-ftime-trace).
void measureHeaders(const ProjectSources& sources, const Config& config, Project& project,
                    std::vector<std::string>& notes, const Progress& progress = {});

}  // namespace dragon_eyes
