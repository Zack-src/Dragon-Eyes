// Ce qu'un fichier dit de l'API : les routes qu'il sert et les requêtes qu'il envoie.
//
// Rien n'est jugé ici : les préfixes, les fonctions d'enveloppe et les imports ne se relient
// qu'une fois tous les fichiers lus.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

namespace dragon_eyes::web {

/// Morceau d'une adresse : texte écrit, paramètre d'une fonction, ou valeur inconnue.
struct UrlPart {
    enum class Kind { Text, Param, Hole };
    Kind kind = Kind::Text;
    std::string text;  ///< Le texte, ou le nom de ce qui le remplace.
    int param = -1;    ///< Position du paramètre.
};
using UrlParts = std::vector<UrlPart>;

/// Champs d'un corps de requête : écrits sur place, ou reçus en paramètre.
struct ApiBody {
    std::optional<std::set<std::string>> keys;  ///< Absent si la liste n'est pas sûre.
    int param = -1;
};

/// Un argument, sous les seuls angles utiles à une requête.
struct ApiArg {
    UrlParts url;         ///< Vide si ce n'est pas un texte.
    unsigned offset = 0;
    int param = -1;       ///< Paramètre transmis tel quel.
    bool object = false;  ///< Objet écrit sur place.
    std::string method;   ///< Options : vide si absente, « ? » si calculée.
    int spread = -1;      ///< Options : « ...options », un paramètre.
    ApiBody body;         ///< Options : ce que « body » ou « data » envoie.
    UrlParts target;      ///< Options : « url » (axios).
    std::optional<std::set<std::string>> keys;  ///< Champs de l'objet lui-même.
};

struct ApiCall {
    std::string object;
    std::string name;
    std::vector<ApiArg> args;
    std::string function;  ///< Fonction qui reçoit les paramètres employés.
    unsigned line = 0;
    unsigned column = 0;
};

struct ApiRoute {
    std::string router;
    std::string method;  ///< « get », « post »..., « all » ou « use ».
    UrlParts path;
    unsigned offset = 0;    ///< Position du chemin écrit.
    bool computed = false;  ///< Chemin qu'on ne sait pas lire.
    std::vector<std::string> mounted;  ///< use() : les noms passés.
    bool serves = false;    ///< use() : répond lui-même sous son préfixe.
    std::optional<std::set<std::string>> reads;  ///< Champs de req.body, si tous connus.
};

struct ApiFacts {
    std::vector<ApiRoute> routes;
    std::vector<ApiCall> calls;
    std::set<std::string> routers;       ///< Variables tenant un Router().
    std::set<std::string> applications;  ///< Variables tenant express().
    std::map<std::string, UrlParts> clients;  ///< axios.create() et son adresse de base.
    std::set<std::string> middlewares;   ///< Fonctions qui passent la main avec next.
    std::vector<std::pair<std::string, unsigned>> literals;  ///< Chemins écrits, et position.
};

ApiFacts readApi(TSNode root, std::string_view source);

}  // namespace dragon_eyes::web
