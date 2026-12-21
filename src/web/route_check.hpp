// Suit les montages de routeurs d'un module à l'autre, puis juge chaque route.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "web/module.hpp"

namespace dragon_eyes::web {

/// Position du module d'où vient un nom importé, ou `modules.size()`.
using ModuleOf = std::function<std::size_t(const Module&, const std::string&)>;

/// Ajoute aux fichiers les constats sur leurs routes.
void checkRoutes(std::vector<Module>& modules, const ModuleOf& moduleOf);

}  // namespace dragon_eyes::web
