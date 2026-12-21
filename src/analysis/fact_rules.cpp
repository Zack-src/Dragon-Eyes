// Règles qui traduisent directement un fait de l'AST en problème.
#include <map>

#include "analysis/rules.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// Remplace « {} » par le détail du fait.
std::string fill(std::string text, const std::string& detail) {
    const auto at = text.find("{}");
    if (at != std::string::npos) text.replace(at, 2, detail);
    return text;
}

/// « {} » est remplacé par le détail du fait dans le message et le conseil.
struct FactRule {
    FactKind kind;
    const char* id;
    const char* description;
    Category category;
    Severity severity;
    const char* message;
    const char* suggestion;
};

constexpr FactRule kFactRules[] = {
    {FactKind::TaintedSink, "security-unvalidated-input",
     "Entrée utilisateur utilisée sans validation préalable", Category::Security, Severity::Error,
     "Donnée externe non validée : {}",
     "Vérifier bornes et contenu avant usage, ou passer par une liste blanche"},
    {FactKind::CStylePointerCast, "security-pointer-cast", "Conversion de pointeur à la C",
     Category::Security, Severity::Warning, "Conversion de pointeur à la C vers {}",
     "Utiliser static_cast, ou reinterpret_cast si la réinterprétation est voulue"},
    {FactKind::ReinterpretCast, "security-reinterpret-cast", "Réinterprétation de la mémoire",
     Category::Security, Severity::Info,
     "reinterpret_cast vers {} : risque d'aliasing ou d'alignement invalide",
     "Envisager std::bit_cast ou std::memcpy"},
    {FactKind::ConstCast, "security-const-cast", "Suppression de const", Category::Security,
     Severity::Warning, "const_cast vers {} : modifier un objet const est un comportement indéfini",
     "Revoir la constance de l'interface appelée"},
    {FactKind::LeakedAllocation, "bug-memory-leak", "Allocation jamais libérée ni transmise",
     Category::Bug, Severity::Error, "{} n'est ni libéré ni transmis dans cette fonction",
     "Utiliser std::unique_ptr ou un conteneur standard"},
    {FactKind::CatchByValue, "bug-catch-by-value", "Exception attrapée par valeur", Category::Bug,
     Severity::Warning, "Exception {} attrapée par valeur : le type dérivé est tronqué",
     "Attraper par référence constante (const T&)"},
    {FactKind::EmptyCatch, "bug-empty-catch", "Exception ignorée en silence", Category::Bug,
     Severity::Warning, "Bloc catch vide : l'erreur disparaît sans trace",
     "Traiter ou journaliser l'erreur, sinon expliquer en commentaire"},
    {FactKind::ExpensiveParam, "perf-pass-by-value", "Paramètre coûteux passé par valeur",
     Category::Performance, Severity::Warning,
     "Paramètre « {} » copié à chaque appel alors qu'il n'est pas modifié",
     "Passer par référence constante, ou std::string_view / std::span"},
    {FactKind::ConstructInLoop, "perf-construct-in-loop", "Objet coûteux construit en boucle",
     Category::Performance, Severity::Warning, "« {} » est reconstruit à chaque tour",
     "Le déclarer avant la boucle et le réutiliser"},
    {FactKind::DoubleLookup, "perf-double-lookup", "Double recherche dans un dictionnaire",
     Category::Performance, Severity::Warning, "{} refait une recherche déjà effectuée",
     "Réutiliser l'itérateur de find(), ou try_emplace()"},
    {FactKind::StringAppendInLoop, "perf-string-append", "Concaténation qui recopie la chaîne",
     Category::Performance, Severity::Warning, "« {} » est recopiée en entier à chaque tour",
     "Utiliser += ou append()"},
    {FactKind::EndlInLoop, "perf-endl-in-loop", "std::endl en boucle", Category::Performance,
     Severity::Info, "std::endl force une écriture à chaque tour", "Utiliser '\\n'"},
    {FactKind::ColumnMajorAccess, "perf-column-major", "Parcours mémoire défavorable au cache",
     Category::Performance, Severity::Warning, "« {} » est parcouru colonne par colonne",
     "Inverser l'ordre des deux boucles"},
    {FactKind::Goto, "maint-goto", "Usage de goto", Category::Maintainability, Severity::Warning,
     "goto rend le flot de contrôle difficile à suivre",
     "Extraire une fonction ou s'appuyer sur RAII"},
    {FactKind::RawNew, "style-raw-new", "Allocation manuelle", Category::Style, Severity::Info,
     "new {} géré manuellement", "Préférer std::make_unique, std::make_shared ou un conteneur"},
    {FactKind::CStyleCast, "style-c-cast", "Conversion à la C", Category::Style, Severity::Info,
     "Conversion à la C vers {}", "Utiliser static_cast<{}>"},
    {FactKind::CArray, "style-c-array", "Tableau C", Category::Style, Severity::Info,
     "« {} » est un tableau C, sans taille ni contrôle de bornes",
     "Utiliser std::array ou std::vector"},
    {FactKind::NullMacro, "style-null-macro", "Macro NULL", Category::Style, Severity::Info,
     "NULL est un entier, pas un pointeur", "Utiliser nullptr"},
    {FactKind::Typedef, "style-typedef", "typedef", Category::Style, Severity::Info, "typedef {}",
     "Préférer using {} = ..."},
    {FactKind::UnboundedScanf, "security-unbounded-scanf",
     "Lecture de chaîne sans largeur maximale", Category::Security, Severity::Error,
     "{}() lit une chaîne sans limite de taille",
     "Indiquer une largeur (ex. %63s) ou utiliser std::getline()"},
    {FactKind::RangeCopy, "perf-range-copy", "Copie de l'élément à chaque tour de boucle",
     Category::Performance, Severity::Warning, "« {} » est copié à chaque tour sans être modifié",
     "Utiliser const auto&"},
    {FactKind::CostlyLoopCondition, "perf-loop-condition",
     "Calcul répété dans la condition de boucle", Category::Performance, Severity::Warning,
     "{} est réévalué à chaque tour (coût quadratique)", "Mémoriser la longueur avant la boucle"},
    {FactKind::UsingNamespaceInHeader, "style-using-namespace-header",
     "using namespace dans un en-tête", Category::Style, Severity::Warning,
     "using namespace s'impose à tous les fichiers incluant cet en-tête",
     "Qualifier les noms dans les en-têtes"},
    {FactKind::MissingReserve, "perf-missing-reserve", "Vecteur agrandi pas à pas",
     Category::Performance, Severity::Info,
     "« {} » est réalloué plusieurs fois alors que sa taille finale est connue",
     "Appeler {}.reserve() avant la boucle"},
    {FactKind::ThrowingMove, "perf-throwing-move", "Déplacement sans noexcept",
     Category::Performance, Severity::Warning,
     "Le déplacement de {} n'est pas noexcept : std::vector copiera ses éléments en grandissant",
     "Ajouter noexcept"},
    {FactKind::UseAfterMove, "bug-use-after-move", "Objet relu après std::move()", Category::Bug,
     Severity::Warning, "Objet vidé par std::move() puis relu : {}",
     "Ne plus s'en servir, lui redonner une valeur, ou ne pas le déplacer"},
    {FactKind::UnsafeHtml, "security-xss", "HTML bâti à partir d'une valeur",
     Category::Security, Severity::Warning, "HTML injecté sans assainissement : {}",
     "Afficher comme du texte, ou assainir avec DOMPurify.sanitize()"},
    {FactKind::DynamicCode, "security-dynamic-code", "Code exécuté à partir d'un texte",
     Category::Security, Severity::Error, "Texte exécuté comme du code : {}",
     "Ne pas exécuter de donnée : l'interpréter avec JSON.parse(), ast.literal_eval()..."},
    {FactKind::ConcatenatedQuery, "security-sql-concat", "Requête SQL bâtie avec des valeurs",
     Category::Security, Severity::Info, "Requête SQL contenant une valeur variable : {}",
     "Passer les valeurs en paramètres liés ($1, ?), et les noms par une liste blanche"},
    {FactKind::ShellCommand, "security-shell-command", "Commande shell bâtie avec des valeurs",
     Category::Security, Severity::Error, "Commande passée au shell : {}",
     "Passer une liste d'arguments, sans shell : execFile(), spawn(), subprocess.run()"},
    {FactKind::HookOrder, "bug-hook-order", "Hook React appelé irrégulièrement",
     Category::Bug, Severity::Error, "{} : React attend les mêmes hooks, dans le même ordre",
     "Appeler le hook en tête du composant, et placer la condition à l'intérieur"},
    {FactKind::EffectDependencies, "bug-effect-deps", "Dépendance absente d'un hook React",
     Category::Bug, Severity::Info, "{} manque(nt) aux dépendances : valeur périmée possible",
     "Ajouter à la liste, ou passer la valeur par une ref"},
    {FactKind::AsyncEffect, "bug-async-effect", "Effet React asynchrone", Category::Bug,
     Severity::Warning, "{} reçoit une fonction async : sa promesse n'est pas un nettoyage",
     "Déclarer la fonction async dans l'effet, puis l'appeler"},
    {FactKind::MissingKey, "bug-missing-key", "Élément de liste sans clé", Category::Bug,
     Severity::Warning, "Élément de liste sans attribut key",
     "Ajouter key={...} avec un identifiant stable de la donnée"},
    {FactKind::IndexKey, "bug-index-key", "Position utilisée comme clé", Category::Bug,
     Severity::Info, "La clé « {} » est la position : l'état suit la place, pas l'élément",
     "Utiliser un identifiant de la donnée si la liste se réordonne"},
    {FactKind::NestedComponent, "perf-nested-component", "Composant défini dans un composant",
     Category::Performance, Severity::Warning,
     "{} est recréé à chaque rendu : son état et son DOM sont perdus",
     "Le déclarer au niveau du module, et lui passer des props"},
    {FactKind::StaleResponse, "bug-stale-response", "Réponse périmée non écartée",
     Category::Bug, Severity::Warning,
     "{} : une réponse lente peut écraser une plus récente",
     "Annuler la requête précédente (AbortController), ou ignorer sa réponse au nettoyage"},
    {FactKind::OpenRoute, "security-route-auth", "Route qui modifie, sans contrôle d'accès",
     Category::Security, Severity::Warning, "{} : modifie sans vérifier qui appelle",
     "Ajouter le contrôle d'accès sur la route ou son routeur, si elle n'est pas publique"},
    {FactKind::UnlimitedRoute, "security-route-limit", "Connexion ou inscription sans limite",
     Category::Security, Severity::Warning, "{} : nombre d'essais illimité",
     "Ajouter un limiteur de requêtes, par adresse et par compte"},
    {FactKind::UnvalidatedRoute, "security-route-input", "Corps de requête non validé",
     Category::Security, Severity::Info, "{} : lit req.body sans le valider",
     "Valider le corps par un schéma avant de s'en servir"},
    {FactKind::SharedLoginLimit, "security-login-account", "Essais de connexion non comptés par compte",
     Category::Security, Severity::Info,
     "{} : les essais sont comptés par adresse, pas par compte",
     "Compter aussi les échecs par nom d'utilisateur : un attaquant change d'adresse"},
    {FactKind::UncleanedSubscription, "bug-effect-cleanup", "Abonnement sans nettoyage",
     Category::Bug, Severity::Warning, "Abonnement jamais retiré : {}",
     "Rendre depuis l'effet une fonction qui appelle removeEventListener() ou clearInterval()"},
    {FactKind::SwallowedError, "bug-swallowed-error", "Erreur avalée", Category::Bug,
     Severity::Warning, "Échec ni montré ni journalisé : {}",
     "Prévenir l'utilisateur ou écrire au journal, sinon dire en commentaire pourquoi se taire"},
    {FactKind::StateMutation, "bug-state-mutation", "État ou prop React modifié sur place",
     Category::Bug, Severity::Warning, "{} modifie la valeur sur place : React ne voit rien changer",
     "Travailler sur une copie : [...liste], toSorted(), toSpliced()"},
    {FactKind::SequentialAwait, "perf-sequential-await", "Attentes en série dans une boucle",
     Category::Performance, Severity::Info, "{} : chaque tour attend le précédent",
     "Lancer les lectures ensemble avec Promise.all(), par lots si elles sont nombreuses"},
    {FactKind::UnknownRoute, "bug-api-route", "Requête vers une route qui n'existe pas",
     Category::Bug, Severity::Warning, "{} : aucune route du serveur ne répond à ce chemin",
     "Corriger l'adresse, ou déclarer la route"},
    {FactKind::WrongMethod, "bug-api-method", "Requête avec une méthode que la route n'accepte pas",
     Category::Bug, Severity::Warning, "{} : méthode non servie",
     "Employer la méthode de la route, ou déclarer celle-ci"},
    {FactKind::BodyMismatch, "bug-api-body", "Champs envoyés différents des champs lus",
     Category::Bug, Severity::Info, "{}", "Donner au champ le même nom des deux côtés"},
};

void reportFacts(const RuleContext& context, const FactRule& rule) {
    forEachFact(context.project(), [&](const Fact& fact, const std::string& symbol) {
        if (fact.kind != rule.kind) return;
        context.report(fact.location, fill(rule.message, fact.detail),
                       fill(rule.suggestion, fact.detail), symbol);
    });
}

struct DangerousFunction {
    Severity severity;
    const char* reason;
    const char* replacement;
};

const std::map<std::string, DangerousFunction>& dangerousFunctions() {
    using enum Severity;
    static const std::map<std::string, DangerousFunction> table{
        {"gets", {Error, "ne peut pas borner sa lecture", "fgets() ou std::getline()"}},
        {"strcpy",
         {Warning, "ne vérifie pas la taille de destination", "std::string ou snprintf()"}},
        {"strcat",
         {Warning, "ne vérifie pas la taille de destination", "std::string ou snprintf()"}},
        {"wcscpy", {Warning, "ne vérifie pas la taille de destination", "std::wstring"}},
        {"wcscat", {Warning, "ne vérifie pas la taille de destination", "std::wstring"}},
        {"sprintf", {Warning, "ne borne pas son écriture", "snprintf() ou std::format()"}},
        {"vsprintf", {Warning, "ne borne pas son écriture", "vsnprintf()"}},
        {"strncpy", {Info, "peut omettre le zéro terminal", "std::string ou snprintf()"}},
        {"strtok", {Info, "conserve un état global, non réentrant", "strtok_r()/strtok_s()"}},
        {"tmpnam",
         {Error, "crée une condition de course sur le fichier", "mkstemp() ou tmpfile()"}},
        {"mktemp", {Error, "crée une condition de course sur le fichier", "mkstemp()"}},
        {"alloca", {Warning, "peut faire déborder la pile sans erreur", "std::vector"}},
        {"_alloca", {Warning, "peut faire déborder la pile sans erreur", "std::vector"}},
        {"system",
         {Warning, "passe par le shell et permet l'injection de commandes",
          "une API de création de processus sans shell"}},
        {"popen",
         {Warning, "passe par le shell et permet l'injection de commandes",
          "une API de création de processus sans shell"}},
        {"_popen",
         {Warning, "passe par le shell et permet l'injection de commandes",
          "une API de création de processus sans shell"}},
        {"rand",
         {Info, "est prévisible, à proscrire pour toute valeur secrète",
          "<random>, ou l'API cryptographique du système"}},
        {"atoi", {Info, "ne signale ni erreur ni débordement", "std::from_chars() ou strtol()"}},
        {"atof", {Info, "ne signale ni erreur ni débordement", "std::from_chars() ou strtod()"}},
    };
    return table;
}

void dangerousFunctionRule(const RuleContext& context) {
    for (const auto& function : context.project().functions) {
        for (const auto& call : function.calls) {
            if (!call.external) continue;
            std::string name = call.calleeName;
            if (name.starts_with("std::")) name.erase(0, 5);
            const auto entry = dangerousFunctions().find(name);
            if (entry == dangerousFunctions().end()) continue;
            const DangerousFunction& danger = entry->second;
            context.report(danger.severity, call.location, name + "() " + danger.reason,
                           std::string("Préférer ") + danger.replacement, function.id);
        }
    }
}

/// Promesse abandonnée : la suite n'attend pas, et une erreur ne sera rattrapée par personne.
void missingAwaitRule(const RuleContext& context) {
    for (const auto& function : context.project().functions) {
        if (!isWebFile(fromUtf8(function.location.file))) continue;
        for (const auto& call : function.calls) {
            if (!call.discarded) continue;
            context.report(call.location, call.calleeName + "() est asynchrone et n'est pas attendue",
                           "Ajouter await ou .catch(), ou écrire void pour dire que c'est voulu",
                           function.id);
        }
    }
}

}  // namespace

void addFactRules(RuleSet& rules) {
    addRule(rules,
            {"security-dangerous-function", "Appel à une fonction C réputée dangereuse",
             Category::Security, Severity::Warning},
            dangerousFunctionRule);
    addRule(rules, {"bug-missing-await", "Fonction asynchrone jamais attendue", Category::Bug,
                    Severity::Info},
            missingAwaitRule);
    for (const FactRule& rule : kFactRules) {
        addRule(rules, {rule.id, rule.description, rule.category, rule.severity},
                [&rule](const RuleContext& context) { reportFacts(context, rule); });
    }
}

}  // namespace dragon_eyes
