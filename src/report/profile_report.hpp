// Présentation d'un profil d'exécution, en texte et pour l'interface graphique.
#pragma once

#include <nlohmann/json.hpp>
#include <ostream>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

void writeProfile(const Profile& profile, std::ostream& out, bool colors);

/// Données de l'onglet Profil : mesures, et code source des fonctions les plus coûteuses.
/// Nul si rien n'a été mesuré.
nlohmann::json profilePayload(const Project& project);

}  // namespace dragon_eyes
