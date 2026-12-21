# Dragon-Eyes

Analyseur de projets C, C++, JavaScript, TypeScript, Python, Go, Java, Rust, C# et PHP : problèmes de sécurité, anomalies, performance et
maintenabilité, avec un graphe interactif des dépendances et la mesure des programmes en cours
d'exécution. L'analyse statique s'appuie sur le véritable
AST de clang (libclang) pour le C et le C++, et sur tree-sitter pour le web, pas sur des
expressions régulières.

```console
dragon-eyes scan ./src/                  # problèmes dans le terminal
dragon-eyes gui                          # rapport interactif dans le navigateur
dragon-eyes graph --include-only         # graphe au format Graphviz
dragon-eyes export --format=json         # résultats complets
dragon-eyes profile ./bin/app -- arg     # exécute et mesure un programme
```

Sans chemin, `graph`, `export` et `gui` reprennent le dernier `scan` lancé depuis le même dossier
(enregistré dans `.dragon-eyes/`).

## Compiler

Prérequis : CMake 3.23, un compilateur C++20 et LLVM 17 ou plus récent avec les fichiers de
développement de libclang.

| Système | Commande |
| --- | --- |
| Windows | `./build.ps1` (Visual Studio 2022 et [LLVM](https://github.com/llvm/llvm-project/releases)) |
| Ubuntu 24.04 | `apt install g++ cmake ninja-build binutils clang-18 libclang-18-dev` puis `cmake --preset release && cmake --build --preset release && ctest --preset release` |

L'exécutable est dans `build/release/bin/`. Visual Studio ouvre directement le dossier ; pour une
solution `.sln` classique : `cmake --preset vs2022`. Si LLVM n'est pas trouvé, ajouter
`-DLLVM_ROOT=<dossier>`.

La première configuration télécharge les grammaires tree-sitter (versions figées, vérifiées par
leur empreinte) : elle demande un accès à GitHub.

### Ubuntu 22.04

Ses paquets s'arrêtent à LLVM 15 et CMake 3.22, tous deux trop anciens. Sans droits
d'administrateur, l'[archive officielle de LLVM 18](https://github.com/llvm/llvm-project/releases/tag/llvmorg-18.1.8)
(`clang+llvm-18.1.8-x86_64-linux-gnu-ubuntu-18.04.tar.xz`, environ 1 Go) convient, avec un CMake
récent (`pip install --user cmake`) :

```console
cmake --preset release -DLLVM_ROOT=$HOME/llvm
cmake --build --preset release
setarch $(uname -m) -R ctest --preset release
```

`setarch -R` évite que ThreadSanitizer refuse de démarrer à cause de l'adressage aléatoire du
noyau. Essayé avec GCC 11.4.

## Projets reconnus

Le chemin peut être un dossier ou un fichier. Dans un dossier, la première source trouvée sert :

1. `compile_commands.json` (racine, `build*/`, `build/*/`, `out/build/*/`), le plus fiable ;
2. solution ou projet Visual Studio (`.sln`, `.slnx`, `.vcxproj`) ;
3. `Makefile`, dont on lit les options `-I`, `-D` et `-std` ;
4. à défaut, tous les fichiers sources du dossier.

Pour un sous-dossier (`scan ./src/`), ces fichiers sont aussi cherchés dans les dossiers parents,
jusqu'à la racine du dépôt Git.

Aucun système de build n'est exécuté : `scan` peut analyser du code inconnu. En contrepartie, les
projets Visual Studio sont interprétés partiellement. Les en-têtes des paquets NuGet et vcpkg déjà
téléchargés sont trouvés ; rien n'est téléchargé. Une note signale les unités mal comprises ; `-I`
ou `includes` permettent alors de compléter. Une unité que la norme demandée ne compile pas est
relue en C++20, et une note le dit.

## Code web

Les fichiers `.js`, `.jsx`, `.mjs`, `.cjs`, `.ts`, `.tsx`, `.mts` et `.cts` du dossier sont
analysés, seuls ou à côté de sources C++. `node_modules`, `dist`, `coverage`, les fichiers
`.min.js`, `.d.ts`, ceux de plus de 1 Mio et le code minifié (plus de 20 Kio, lignes de plus de 500
caractères en moyenne) sont ignorés. Rien n'est exécuté : les alias
d'import sont lus dans `tsconfig.json`, `jsconfig.json` et `vite.config.*`.

Règles actives : complexité, taille et imbrication des fonctions, code dupliqué ou jamais appelé,
imports inutiles, introuvables ou circulaires, architecture, variables globales modifiées, `catch`
vides, secrets, cryptographie, TLS et adresses en clair.

Sécurité web : HTML injecté (`security-xss`), texte exécuté (`security-dynamic-code`), requête
SQL et commande shell bâties avec des valeurs (`security-sql-concat`, `security-shell-command`),
et fonction `async` jamais attendue (`bug-missing-await`). Ces règles ne suivent pas les
valeurs : ce qui n'est ni fixe ni assaini est signalé, à vérifier. Une constante en
`MAJUSCULES` est tenue pour fixe. `bug-missing-await` n'est qu'un conseil : une fonction qui confie ses erreurs à
une autre, hors de portée de l'analyse, est signalée à tort. Une fonction qui n'attend que pour
écrire un journal n'est pas signalée.

**Saisies suivies d'une fonction à l'autre** : ce qui vient de `req.body`, `req.query`,
`location`... est suivi à travers les appels et les imports jusqu'à une requête SQL
(`security-sql-injection`), un chemin de fichier (`security-path-traversal`), `eval`,
`innerHTML` ou une commande (`security-unvalidated-flow`), et les secrets jusqu'aux journaux.
Une injection ainsi établie remplace le simple `security-sql-concat`. Ce signalement est aussi tu quand chaque morceau de la requête vient d'un texte écrit dans le
code, chez tous les appelants. La preuve ignore qu'une liste peut être modifiée par une fonction
à qui on la passe. Une valeur passée par
`this`, un appel sur un objet inconnu ou une variable de module n'est pas suivie : l'absence
d'injection signalée ne prouve rien.

React : hooks sous condition ou après un retour (`bug-hook-order`), dépendances manquantes
(`bug-effect-deps`, le commentaire ESLint `react-hooks/exhaustive-deps` est respecté), effet
`async`, liste sans `key` ou indexée par position, composant défini dans un composant, et
chargement relancé dont la réponse tardive n'est pas écartée (`bug-stale-response`).

Habitudes à risque, signalées seulement quand le doute n'est pas permis :

- `bug-effect-cleanup` : écouteur (`window`, `document`, ref) ou `setInterval` posé par un effet et
  jamais retiré. Un objet créé dans l'effet, `{ once }`, `{ signal }` ou un nettoyage rendu par une
  fonction inconnue font taire la règle ;
- `bug-swallowed-error` : `.catch(() => undefined)`, `null` ou `{}` dont le résultat n'est lu par
  personne. Un commentaire, un échec sans conséquence (`play()`, `close()`...) ou un retour arrière
  dans un `catch` sont admis ;
- `bug-state-mutation` : `push`, `splice`, `sort` ou `reverse` sur un tableau venu de `useState` ou
  des props ;
- `perf-sequential-await` : lectures (`get…`, `fetch…`, `find…`) attendues une à une dans un
  `for...of`, sans autre instruction que le rangement du résultat. Un commentaire suffit à dire que
  l'ordre est voulu.

Les fichiers de test ne sont pas jugés sur les erreurs avalées ni les attentes en série.

Composants : quand un `Button`, `TextField`, `Select`, `DataTable` ou `Dialog` du projet est importé
par au moins deux fichiers, la balise écrite à la main ailleurs est signalée (`maint-raw-element`).
Ils sont reconnus à leur nom ; le dossier `ui` ou `components` qui les contient est exempté. Une
balise qui reprend au moins 60 % des classes d'une variante (table `variants` du composant, ou à
défaut son style de base) est signalée à part, avec la variante à employer (`maint-copied-style`).

Deux composants dont les arbres JSX ont au moins 70 % de traits communs (balises, emboîtement,
attributs, classes ; ni les textes ni les valeurs) sont signalés en famille
(`maint-duplicate-component`, seuil `similarity`). Il faut au moins 8 éléments, les dessins SVG ne
comptant pas.

Un morceau d'au moins 6 éléments écrit à l'identique à plusieurs endroits (mêmes balises, attributs
et classes) est signalé une fois, avec toutes ses copies (`maint-repeated-jsx`, seuil `elements`).
Il est tu quand les composants entiers sont déjà signalés comme doublons.

Pas encore : Svelte et Vue. Sans les
types, les appels ne sont reliés que par les noms et les imports : un appel sur un objet
quelconque n'apparaît pas dans le graphe.

## Autres langages

Les autres langages passent par un moteur commun, piloté par une fiche qui dit quels nœuds de la
grammaire tree-sitter sont des fonctions, des branches, des appels ou des imports.

| Langage | Fiche | Imports suivis | Fonctions jamais appelées |
| --- | --- | --- | --- |
| Python | `python.json` | oui | noms en `_` |
| Go | `go.json` | non (le compilateur les vérifie) | noms en minuscule, par paquet |
| Java | `java.json` | classes du projet | méthodes `private` |
| Rust | `rust.json` | non | fonctions sans `pub`, sous-modules compris |
| C# | `csharp.json` | non | méthodes `private`, hors classes `partial` |
| PHP | `php.json` | non | méthodes `private` |

Partout : complexité et taille des fonctions, code dupliqué, secrets, adresses en clair, `catch`
vide, commandes shell, code exécuté et requêtes SQL bâties avec des valeurs, selon ce que la fiche
liste.

C'est une analyse **moins fine** que celle du C++ : ni types ni suivi des valeurs, et un graphe
relié par les seuls noms. Un bon score ne veut pas dire que le code est sûr. PHP n'a été essayé
que sur les fixtures.

Ajouter un langage : une ligne dans `cmake/Languages.cmake`, sa fiche dans `resources/languages/`,
puis des fixtures fautives et saines. Les clés d'une fiche sont décrites dans
`src/generic/language.hpp`.

## Routes Express

Chaque route est jugée avec les protections qu'elle hérite des `use()`, de fichier en fichier :
écriture sans contrôle d'accès (`security-route-auth`), connexion ou inscription sans limite
d'essais (`security-route-limit`), `req.body` lu sans validation (`security-route-input`).

Les protections sont reconnues à leur nom (`requireUser`, `auth`, `limiter`...) ou, pour une
fonction écrite sur place ou importée, à sa réponse 401 ou 403. L'application ou le routeur peut
être déclaré dans un autre fichier. Une réponse 400 écrite à la main, ou `req.body` confié à une
fonction `parse…`, vaut validation. Une route d'un routeur dont le montage n'est
pas compris n'est pas jugée. Ce qu'un contrôle vérifie réellement n'est pas examiné.

## Front contre back

Les requêtes du front (`fetch`, axios, et les fonctions du projet qui les enveloppent, du genre
`postJson("/api/...")`) sont confrontées aux routes Express du même dossier :

- `bug-api-route` : aucune route ne répond à ce chemin ;
- `bug-api-method` : la route existe, mais pas avec cette méthode ;
- `bug-api-body` : un champ est envoyé sous un nom et lu sous un autre.

La règle préfère se taire : projet sans route, adresse calculée, adresse complète, préfixe que
nulle route ne commence, routeur dont le montage n'est pas compris, `use()` d'un préfixe qui n'est
ni un routeur ni un intermédiaire reconnu. Une adresse précédée d'une base (`${base}/api/...`)
n'est jugée que si la plupart des chemins demandés à cette base existent. Quand des routes sont
enregistrées avec un chemin calculé (`app.post(chemin, ...)` dans une boucle), un chemin écrit
ailleurs dans le code est tenu pour l'un d'eux. Les champs ne sont comparés que si l'objet envoyé
et les lectures de `req.body` sont écrits en entier. Les tests et les bouchons ne comptent pas.

Pas vus : les routes d'autres serveurs (Fastify, Nest, Next), les enveloppes écrites comme méthodes
d'une classe, les adresses prises dans une constante d'un autre fichier, et les routes que
personne n'appelle.

## Schéma SQL

Les fichiers `.sql` du dossier disent ce qui est unique. Les requêtes écrites dans le code, quel
que soit le langage, leur sont comparées :

- `bug-case-unique` : une colonne cherchée avec `lower()` mais unique seulement avec la casse ;
- `bug-check-then-insert` : une recherche suivie d'une insertion, sans unicité ni verrou.

Sans fichier `.sql`, ces deux règles se taisent. Les requêtes assemblées par un ORM ne sont pas
vues.

## Comptes et ventes

- `security-reset-token` : un mot de passe est changé sans retirer les autres liens de
  réinitialisation du compte ;
- `bug-case-code` : un code produit en majuscules est cherché tel que saisi ;
- `bug-unguarded-field` : une requête masque un champ selon un état à un endroit, et le livre tel
  quel à un autre ;
- `security-login-account` : la connexion est limitée par adresse, mais pas par compte.

Les trois premières lisent le SQL écrit dans le code, quel que soit le langage ; la dernière ne
vaut que pour les routes Express. Ce sont des indices tirés des noms et de la forme des requêtes.

## Exécution des requêtes

- `bug-unfiltered-write` : `UPDATE` ou `DELETE` sans `WHERE`, hors tables temporaires, variables de
  table et fonctions qui annoncent tout vider (`clear…`, `reset…`) ;
- `perf-query-in-loop` : la même lecture exécutée pour chaque élément d'une collection (« N+1 »), sauf si
  le nom de la table est calculé ;
- `bug-missing-transaction` : un remplacement (`DELETE` puis `INSERT`) ou des écritures dans des
  tables liées, sans transaction. La règle se tait si le fichier ou un appelant parle de
  transaction, si la connexion est reçue en paramètre, et en Python ;
- `bug-unknown-column` : colonne écrite par `INSERT` ou `UPDATE` mais absente de la table telle que
  les fichiers `.sql` la créent.

Seules les requêtes écrites d'un seul tenant et exécutées telles quelles (`query`, `exec`,
`execute`, `prepare`...) sont jugées pour les trois premières. Une requête assemblée, passée à une
fonction maison ou bâtie par un ORM n'est pas vue, pas plus qu'une requête lancée par une fonction
appelée dans la boucle. Tests, migrations et jeux de données sont ignorés.

## Analyse approfondie

`--deep` ajoute l'exécution symbolique de clang, qui suit les chemins d'exécution pour trouver
fuites mémoire et pointeurs nuls. Elle est nettement plus lente.

## Analyses sur tout le projet

- **Entrées utilisateur** : `security-unvalidated-flow` suit une valeur extérieure à travers les
  appels, jusqu'à une commande, un indice ou une taille non vérifiés.
- **Concurrence** : `bug-data-race`, `bug-missing-lock`, `bug-deadlock` et `bug-unreleased-lock`.
  Ce sont des heuristiques : un signalement est une piste, pas une preuve.
- **Code mort** : `maint-dead-code` signale les fonctions qu'aucun code du projet n'utilise. La
  règle se tait pour une bibliothèque, ou si trop de fichiers ne compilent pas.
- **Inclusions** : `maint-unused-include`. `--header-cost` mesure en plus le temps de compilation
  de chaque en-tête.
- **Architecture** : `maint-architecture` applique les dépendances interdites décrites dans la
  configuration.

Les règles concernées portent leurs numéros CWE et CERT, repris dans les exports.

## Mauvaises pratiques

- **Secrets** : `security-hardcoded-secret` repère mots de passe, clés et jetons écrits dans le
  code. Le rapport n'en recopie jamais la valeur. Seuls les fichiers C et C++ actuels sont lus, pas
  l'historique Git.
- **Cryptographie et réseau** : `security-weak-crypto`, `security-predictable-random`,
  `security-disabled-tls`, `security-cleartext-url`.
- **Échecs ignorés** : `bug-ignored-result` signale les appels dont le résultat doit être testé
  (`setuid`, `fread`, `realloc`...) et les fonctions `[[nodiscard]]`. Écrire
  `static_cast<void>(f())` indique que c'est voulu.
- **Injections** : `security-sql-injection` et `security-path-traversal` suivent une saisie, un
  fichier ou une donnée réseau jusqu'au texte d'une requête ou à un nom de fichier, y compris d'une
  fonction à l'autre. Les valeurs liées à une requête préparée sont admises. Un chemin donné en
  argument du programme ou dans l'environnement aussi.
- **Secrets affichés** : `security-sensitive-log` signale une variable ou un champ nommé
  `password`, `apiKey`... écrit à l'écran ou dans un journal, même à travers une autre fonction. Une
  fonction dont le nom contient `mask`, `redact`, `hash` ou `encrypt` rend la valeur sûre.
- **Objets déplacés** : `bug-use-after-move` signale une variable relue après `std::move()`.
- **Champs inutiles** : `maint-unused-field` signale un champ privé que rien ne lit.
- **Performance** : `perf-missing-reserve`, `perf-throwing-move`, `perf-struct-padding`.

## Adopter l'outil sur un projet existant

```console
dragon-eyes baseline .      # accepte les problèmes actuels
dragon-eyes scan .          # ne montre plus que les nouveaux
```

La référence est le fichier `dragon-eyes-baseline.json`, à la racine du projet, à ajouter au dépôt.
Un problème y est reconnu à sa règle, à son fichier et au texte de sa ligne : déplacer du code ne le
rend pas nouveau, modifier ou renommer, si. Les problèmes acceptés restent comptés dans le score et
visibles avec `--no-baseline`. `--fail-on` ne tient compte que des nouveaux.

Ne pas accepter ainsi un secret trouvé dans le code : il faut le révoquer.

## Analyse dynamique

> **Attention** : contrairement aux autres commandes, `profile` exécute réellement le programme,
> avec vos droits. Ne l'employer que sur un programme de confiance.

```console
dragon-eyes profile ./bin/app -- --option valeur
dragon-eyes gui                                    # onglet Profil
```

Sont mesurés : temps par fonction et par ligne, graphe des appels observés, allocations et mémoire
jamais libérée, activité et attente de chaque fil, pile complète en cas de plantage. `--project`
désigne les sources si elles ne sont pas celles du dernier scan, `--duration` arrête le programme
après un délai et `--no-allocations` allège la mesure.

Le programme doit être compilé avec ses informations de débogage (`/Zi` et `/DEBUG`, ou `-g`).
Limites :

- les temps viennent d'un échantillonnage, une fois par milliseconde au mieux (souvent toutes les
  4 ms sous Linux) : ce sont des estimations, et le nombre exact d'appels n'est pas connu ;
- suivre les allocations ralentit un programme qui en fait beaucoup ; ce surcoût est exclu des
  temps par fonction ;
- « jamais libéré » comprend la mémoire gardée volontairement jusqu'à la fin ;
- Windows : programmes x64 seulement, noms lus dans les `.pdb` de Visual Studio ;
- Linux : programmes liés dynamiquement à la glibc ; `addr2line` (binutils) est nécessaire pour les
  noms. Les attentes suivies sont les mutex, `pthread_join` et `nanosleep`.

## Erreurs mémoire et accès concurrents

> **Attention** : comme `profile`, `sanitize` exécute réellement le programme, avec vos droits.

Compiler d'abord le programme avec un sanitizer, dans un dossier à part :

| Compilateur | Erreurs mémoire, fuites, comportements indéfinis | Accès concurrents |
| --- | --- | --- |
| GCC, Clang (Linux) | `-g -fsanitize=address,undefined` | `-g -fsanitize=thread` |
| Visual Studio | `/Zi /fsanitize=address` (ni fuites, ni comportements indéfinis) | Non disponible |

```console
dragon-eyes sanitize ./build-asan/app -- --option valeur
dragon-eyes sanitize ctest -- --test-dir build-asan     # tous les tests d'un coup
```

Chaque erreur est rattachée à la fonction du projet en cause, avec l'endroit où la mémoire a été
libérée ou l'accès concurrent : règles `bug-runtime-memory`, `bug-runtime-race`,
`bug-runtime-undefined` et `bug-runtime-leak`. `--fail-on=error` en fait un contrôle de CI.

- Seul le code réellement exécuté est vérifié : mieux vaut lancer les tests qu'un simple démarrage.
- AddressSanitizer s'arrête à la première erreur. La corriger, puis relancer.
- Sous Linux, `llvm-symbolizer` ou `addr2line` donne les noms et les lignes.
- GCC : si `address` et `undefined` sont réunis, les comportements indéfinis trouvés par un
  programme que `ctest` lance ne sont pas récupérés. Compiler alors `undefined` à part, ou avec
  Clang.
- Windows : lancer depuis « x64 Native Tools Command Prompt », qui connaît la DLL nécessaire.

## Configuration

`dragon-eyes.json` à la racine du projet analysé (toutes les clés sont facultatives) :

```json
{
  "exclude": ["tests/fixtures", "**/generated/**"],
  "includes": ["libs/include"],
  "defines": ["MY_FEATURE=1"],
  "standard": "c++20",
  "minSeverity": "info",
  "architecture": [
    { "from": "core/", "forbid": ["ui/"], "reason": "le cœur ne dépend pas de l'affichage" }
  ],
  "rules": {
    "style-c-array": false,
    "maint-goto": "error",
    "maint-complexity": { "threshold": 20, "severity": "warning" }
  }
}
```

`dragon-eyes rules` liste les règles. Seuils modifiables :

| Règle | Clés (valeur par défaut) |
| --- | --- |
| `maint-complexity` | `threshold` (15) |
| `maint-cognitive-complexity` | `threshold` (25) |
| `maint-deep-nesting` | `threshold` (4) |
| `maint-long-function` | `threshold` (80) |
| `maint-too-many-params` | `threshold` (6) |
| `maint-large-class` | `methods` (25), `fields` (20) |
| `maint-low-cohesion` | `groups` (1), `minMethods` (6) |
| `maint-duplicate-code` | `tokens` (80), `lines` (8) |
| `maint-duplicate-component` | `similarity` (70) |
| `maint-repeated-jsx` | `elements` (6) |
| `perf-struct-padding` | `bytes` (8), `percent` (20) |

Pour ignorer un cas précis, dans le code, sur la ligne ou juste au-dessus :

```cpp
auto value = (int)ratio;  // dragon-eyes-ignore: style-c-cast
```

## Intégration continue

`--fail-on=error` renvoie le code 1 si un problème atteint ce niveau (2 : mauvaise utilisation,
3 : échec). Le format SARIF est reconnu par GitHub, GitLab, Visual Studio et VS Code :

```console
dragon-eyes scan . --format=sarif -o dragon-eyes.sarif --fail-on=error
```

### Seulement ce qui a changé

```console
dragon-eyes scan . --diff                                # avant de commiter
dragon-eyes scan . --diff=origin/main --fail-on=warning  # demande de fusion
```

`--diff [référence]` compare les fichiers de travail à une référence Git (`HEAD` par défaut),
fichiers non suivis et non ignorés compris. Tout le projet est analysé, puis seuls sont montrés,
et comptés par `--fail-on`, les problèmes d'un fichier modifié : ceux des lignes et des fonctions
touchées, ceux situés hors de toute fonction, et ceux dont le message renvoie à un tel endroit
(doublon, flux). Le score reste celui du projet entier.

- Un problème provoqué dans un fichier ou une fonction intacts (dernier appel supprimé, par
  exemple) n'est pas montré : garder un `scan` complet sur la branche principale.
- Un fichier renommé compte comme nouveau. Les changements d'un sous-module ne sont pas lus.
- La référence doit être présente : en CI, ne pas se limiter à un clone d'un seul commit. Pour
  ce qu'une branche apporte depuis qu'elle a divergé, donner `$(git merge-base origin/main HEAD)`.
- `git` est lancé dans le dépôt, qui doit être de confiance : ses filtres configurés s'appliquent,
  comme avec `git diff`.

## Plugins

Un plugin est une bibliothèque partagée qui ajoute des règles ou des formats d'export. Voir
[docs/plugins.md](docs/plugins.md) et l'exemple complet de [plugins/example](plugins/example).

## Documentation

- [Architecture](docs/architecture.md)
- [Écrire un plugin ou une règle](docs/plugins.md)
- [Avancement par rapport au cahier des charges](docs/avancement.md)
