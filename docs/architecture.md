# Architecture

```
chemin ─> project/ ─> parser/ ─> Project ─> analysis/ ─> Project + problèmes ─> report/
          (unités)    (libclang)  (faits)   (règles)                            graph/
```

| Dossier | Rôle |
| --- | --- |
| `include/dragon_eyes/` | API publique : modèle, règles, plugins |
| `src/project/` | Découverte des sources et options, configuration, historique Git |
| `src/parser/` | Extraction depuis l'AST, en parallèle, une unité par tâche |
| `src/web/` | Frontal JavaScript et TypeScript (tree-sitter), vers le même modèle |
| `src/generic/` | Moteur des autres langages, décrits par une fiche |
| `resources/languages/` | Les fiches, embarquées dans l'exécutable |
| `src/analysis/` | Règles et moteur |
| `src/profile/` | Exécution mesurée d'un programme, seul dossier à lancer du code utilisateur |
| `src/profile/agent/` | Bibliothèque chargée dans le programme mesuré |
| `src/graph/` | Graphe de dépendances et cycles |
| `src/report/` | Exports, cache JSON |
| `src/plugin/` | Chargement dynamique |
| `src/cli/` | Commandes |
| `resources/report.html` | Interface graphique, embarquée dans l'exécutable |

## Choix structurants

**Des faits, puis des règles.** Le parseur ne juge pas : il note par exemple « `const_cast` ligne
12 » ou « paramètre coûteux jamais modifié » dans le modèle `Project`. Les règles ne voient que ce
modèle. Elles restent ainsi courtes, testables et accessibles aux plugins sans dépendre de
libclang, et le modèle peut être enregistré puis rechargé.

**Les avertissements de clang sont réutilisés.** Variables non initialisées, formats et
comparaisons douteuses viennent de ses propres analyses de flot, regroupées par thème dans
`compiler_rules.cpp`.

**L'interface est une page HTML autonome.** Pas de dépendance à Qt, même rendu partout, et le
rapport se partage comme un simple fichier.

**Le code analysé n'est pas de confiance.** Aucun script de build n'est exécuté, les options de
compilation passent par une liste blanche (`sanitizeArguments`), les processus sont lancés sans
shell, le rapport n'insère le code qu'en texte, et la configuration d'un projet ne peut pas charger
de plugin.

## Analyse dynamique

```
programme ─> capture (Windows ou Linux) ─> Capture ─> builder ─> Project::profile ─> règles, rapports
   └─ agent ─> table partagée ──────┘      (adresses)  (fonctions du projet)
```

- **Windows** : Dragon-Eyes agit en débogueur. Il reçoit modules, fils et exceptions, et relève
  les piles entre deux évènements. L'agent, chargé avant le point d'entrée, redirige les fonctions
  de tas importées par les modules.
- **Linux** : l'agent, chargé par `LD_PRELOAD`, fait tout depuis l'intérieur : signal `SIGPROF`,
  remplacement de `malloc`, `pthread_create` et `pthread_mutex_lock`, signaux de plantage.
- L'agent écrit sans verrou ni allocation dans une **table partagée**, lue après la fin du
  programme : un plantage ne perd rien.
- `builder.cpp`, commun aux deux, rattache chaque adresse à une fonction du modèle par son fichier
  et sa ligne. Le temps d'une bibliothèque revient à la fonction du projet qui l'appelle.

`sanitize` n'emploie pas l'agent : les sanitizers remplacent eux aussi les fonctions d'allocation.
Ils écrivent leurs rapports dans un dossier temporaire désigné par `ASAN_OPTIONS` et semblables,
que `sanitizer_log.cpp` relit une fois le programme terminé.

## Limites connues

- Suivi des entrées utilisateur : toute comparaison de la valeur dans une condition compte comme
  une validation. Une valeur rangée dans un champ ou un conteneur n'est plus suivie entre fonctions.
- Secrets : reconnus au nom de la variable ou du champ. Rangé dans une variable au nom neutre par
  une autre fonction que celles du projet, un mot de passe passe inaperçu.
- Objets déplacés : seules variables locales et paramètres sont suivis, dans une même fonction.
- Concurrence : seuls verrous, lancements et `join()` sont compris, pas les variables de condition
  ni les files maison. Un champ n'est supposé partagé que si sa classe a un verrou ou lance un fil.
- Les appels via pointeur de fonction, ou dépendant d'un paramètre de template, ne sont pas reliés
  à leur cible dans le graphe.
- Un en-tête est analysé avec les options de la première unité qui l'inclut.

## Ajouter une règle intégrée

1. Si l'information manque, ajouter un `FactKind` dans `model.hpp`, son nom dans
   `serialization.cpp`, et le produire dans `src/parser/` : `call_analyzer.cpp` pour un appel,
   `taint_tracker.cpp` pour une entrée extérieure, `body_analyzer.cpp` sinon.
2. Déclarer la règle dans la famille voulue de `src/analysis/`.
3. Ajouter à `tests/fixtures/defects/defects.cpp` une fonction fautive et une variante correcte,
   puis leurs noms dans `tests/test_analysis.cpp`.

`tests/fixtures/clean` doit toujours donner zéro problème : c'est le garde-fou contre les faux
positifs.
