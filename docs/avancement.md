# Avancement par rapport au cahier des charges

| Section | État | Remarques |
| --- | --- | --- |
| 2.1 Projets `.sln`, `.vcxproj`, Makefile | Fait | Interprétés sans exécuter le build. `compile_commands.json` couvre CMake |
| 2.1 Index, appels, globales, inclusions, héritage | Fait | |
| 2.2 Style, complexité, refactorisation | Fait | Indique le bloc de lignes à extraire |
| 2.2 Optimisations | Fait | Copies, constructions en boucle, doubles recherches, parcours mémoire |
| 2.3 Fonctions dangereuses, entrées non validées, casts | Fait | Entrées suivies entre fonctions ; étiquettes CWE et CERT |
| 2.3 Secrets, cryptographie, TLS, échecs ignorés | Fait | Ajout hors cahier des charges |
| 2.3 Injections SQL et de chemin, secrets journalisés, `std::move`, champs inutiles | Fait | Ajout hors cahier des charges |
| Référence de départ (`baseline`) | Fait | Ajout hors cahier des charges |
| 2.3 Concurrence, code mort, inclusions, architecture | Fait | Ajout hors cahier des charges |
| 2.3 Sécurité web : XSS, code exécuté, requêtes, commandes, routes Express | Fait | Ajout hors cahier des charges. Protections des routes reconnues à leur nom |
| 2.3 Schéma SQL face aux requêtes | Fait | Ajout hors cahier des charges. Lecture simple du SQL ; les ORM ne sont pas vus |
| 2.3 Comptes : liens de réinitialisation, limite par compte, codes saisis, champs masqués | Fait | Ajout hors cahier des charges. Reconnus aux noms et à la forme des requêtes |
| React : hooks, effets, listes, réponses périmées | Fait | Ajout hors cahier des charges |
| 2.3 Fuites, pointeur nul, non initialisé | Fait | Complété par `--deep` et par `profile` |
| 2.3 Fonctions longues, grosses classes, duplications | Fait | Variables renommées comprises |
| 3.1 Graphe interactif | Fait | Fichiers, classes ou symboles ; filtres, zoom, criticité |
| 3.2 CLI | Fait | |
| 3.2 Interface graphique | Fait | Page HTML autonome plutôt qu'application native |
| 3.2 Vue chronologique Git | Fait | Commits, journal, fichiers modifiés et complexes |
| 4.1 Autres langages | Fait | JavaScript, TypeScript et React ; Python, Go, Java, Rust, C# et PHP par le moteur générique |
| 4.1 Configuration YAML, TOML | À faire | JSON seulement |
| 4.2 Plugins : règles et exporteurs | Fait | |
| 4.2 Connecteurs VS Code, GitLab | Partiel | Via SARIF ; pas de connecteur dédié |
| 5 Plugins IDE | À faire | Long terme |
| 6 Temps par fonction, heatmap, appels réels | Fait | Échantillonnage : pas de nombre d'appels, ni de temps moyen ou maximal par appel |
| 6 Erreurs mémoire, accès concurrents (`sanitize`) | Fait | Ajout hors cahier des charges. Programme à compiler avec `-fsanitize` ; ThreadSanitizer sous Linux seulement |
| 6 Plantages, allocations, fils | Fait | Windows x64 et Linux |

## Niveau d'analyse selon le langage

| Langage | Analyse | Saisies suivies d'une fonction à l'autre |
| --- | --- | --- |
| C, C++ | AST de clang, types compris | oui |
| JavaScript, TypeScript | tree-sitter, noms et imports | oui |
| Python, Go, Java, Rust, C#, PHP | moteur générique : structure et motifs | non |

PHP n'a été essayé que sur les fixtures.

## Suite proposée

1. **Cache par unité** : ne réanalyser que les fichiers modifiés.
2. **Suivi des valeurs pour Python**, puis les autres langages du moteur générique.
3. **Comparer deux profils**, avant et après une optimisation.
4. **Svelte et Vue** ; Kotlin, Ruby, Swift par de nouvelles fiches.
