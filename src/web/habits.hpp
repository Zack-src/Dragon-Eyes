// Mauvaises habitudes du web : abonnements, erreurs avalées, états modifiés, attentes en série.
// Chaque règle préfère se taire dans le doute.
#pragma once

#include <string_view>
#include <vector>

#include "web/react.hpp"

namespace dragon_eyes::web {

/// Écouteur ou minuterie posé par un effet, et que rien ne retire.
std::vector<ReactFinding> inspectSubscriptions(TSNode call, std::string_view source);

/// « .catch(() => null) » dont personne ne lit le résultat.
std::vector<ReactFinding> inspectSwallowedError(TSNode call, std::string_view source);

/// « push », « sort »... appliqués à un état ou à une prop d'un composant.
std::vector<ReactFinding> inspectStateMutations(TSNode function, std::string_view name,
                                                std::string_view source);

/// Lectures indépendantes attendues une à une dans un « for...of ».
std::vector<ReactFinding> inspectSequentialAwait(TSNode loop, std::string_view source);

}  // namespace dragon_eyes::web
