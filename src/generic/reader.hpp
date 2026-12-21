// Faits d'un fichier lu à l'aide d'une fiche de langage.
#pragma once

#include <string>
#include <string_view>

#include "generic/language.hpp"
#include "web/module.hpp"

namespace dragon_eyes::generic {

/// `path` : chemin relatif à la racine. Pour chaque inclusion, `bindings` donne les noms qu'elle
/// apporte et `imports` leur origine ; `spelling` est le module tel qu'écrit.
web::Module readFile(const Language& language, const std::string& path, std::string_view source);

}  // namespace dragon_eyes::generic
