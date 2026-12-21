// Identifiants qui désignent un secret.
#pragma once

#include <string_view>

namespace dragon_eyes {

/// Vrai si le nom ne laisse aucun doute : `password`, `apiKey`, `access_token`...
bool namesCredential(std::string_view identifier);

/// Idem, avec les noms ambigus : `token` peut aussi venir d'un analyseur syntaxique, `pwd` être un
/// dossier.
bool namesSecret(std::string_view identifier);

}  // namespace dragon_eyes
