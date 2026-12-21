// Reconnaissance de secrets écrits en clair.
#pragma once

#include <string>
#include <string_view>

#include "util/secret_names.hpp"

namespace dragon_eyes {

/// Nature du secret contenu dans ce texte (« jeton GitHub »...), ou vide. Ne se fie qu'à la forme.
std::string secretKind(std::string_view text);

/// Vrai si le texte ressemble à un vrai mot de passe ou jeton, et non à un libellé ou un exemple.
bool looksSecret(std::string_view value);

}  // namespace dragon_eyes
