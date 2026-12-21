// Exécution des règles : configuration, suppressions, tri et score.
#pragma once

#include <memory>
#include <vector>

#include "dragon_eyes/rule.hpp"
#include "project/config.hpp"

namespace dragon_eyes {

using RuleSet = std::vector<std::unique_ptr<Rule>>;

/// Règles livrées avec l'outil.
RuleSet builtinRules();

/// Remplit `project.issues` et `project.score`.
void analyze(Project& project, const RuleSet& rules, const Config& config);

/// Score de 0 à 100 d'un ensemble de problèmes rapporté au volume de code.
double computeScore(const std::vector<Issue>& issues, unsigned codeLines);

}  // namespace dragon_eyes
