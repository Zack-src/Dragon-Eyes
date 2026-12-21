// Inventaire des routes Express : qui peut les appeler, à quel rythme, avec quelles données.
//
// Les protections s'héritent d'un routeur à l'autre et d'un fichier à l'autre : elles ne se
// jugent qu'une fois tous les montages connus.
#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

namespace dragon_eyes::web {

struct Protection {
    bool guard = false;    ///< Refuse qui n'est pas identifié ou autorisé.
    bool limiter = false;  ///< Borne le nombre d'essais.
    bool validator = false;
    bool perAccount = false;  ///< La limite dépend du compte visé, pas seulement de l'adresse.

    void add(const Protection& other) {
        guard |= other.guard;
        limiter |= other.limiter;
        validator |= other.validator;
        perAccount |= other.perAccount;
    }
};

/// `routeur.use(...)` ou une route, dans l'ordre du fichier.
struct RouterStep {
    std::string router;
    std::string method;  ///< Vide pour use().
    std::vector<std::string> paths;
    Protection protection;
    std::vector<std::string> mounted;  ///< Noms passés tels quels : peut-être des routeurs.
    bool readsBody = false;
    bool inert = false;  ///< La fonction, écrite sur place, ne lit rien de la requête.
    bool countsAttempts = false;  ///< La fonction tient elle-même un compte des essais.
    unsigned line = 0;
    unsigned column = 0;
};

struct Routing {
    std::set<std::string> routers;  ///< Variables tenant un Router() ou l'application.
    std::set<std::string> applications;
    std::set<std::string> refusers;  ///< Fonctions qui répondent « non autorisé ».
    std::vector<RouterStep> steps;
};

Routing readRouting(TSNode root, std::string_view source);

}  // namespace dragon_eyes::web
