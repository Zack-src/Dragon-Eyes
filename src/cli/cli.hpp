// Interface en ligne de commande.
#pragma once

#include <string>
#include <vector>

namespace dragon_eyes {

/// Codes de sortie, exploitables en CI.
enum ExitCode { kSuccess = 0, kIssuesFound = 1, kUsageError = 2, kFailure = 3 };

/// `arguments` ne contient pas le nom du programme. Vide : mode interactif.
int runCli(const std::vector<std::string>& arguments);

}  // namespace dragon_eyes
