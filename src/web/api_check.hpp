// Confronte les requêtes du front aux routes Express du même projet.
#pragma once

#include <vector>

#include "web/module.hpp"
#include "web/route_check.hpp"

namespace dragon_eyes::web {

/// Ajoute aux fichiers les requêtes qu'aucune route n'attend telles quelles.
void checkApi(std::vector<Module>& modules, const ModuleOf& moduleOf);

}  // namespace dragon_eyes::web
