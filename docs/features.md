# Features à ajouter

★ = à faire en premier. Taille : **P** petite, **M** moyenne, **G** grosse.

Ordre proposé : composant existant non utilisé, composants en double, cohérence front/back.

## 1. Composants et réutilisation

| | Feature | Ce qui serait signalé | Taille |
| --- | --- | --- | --- |
| ✔ | Élément en dur alors qu'un composant existe (fait : `maint-raw-element`) | `<button>` brut alors que `Button.tsx` existe (DeepAdmin : 67 `<button>` et 5 `<input>`, pas forcément tous à remplacer) | M |
| ✔ | Composants en double (fait : `maint-duplicate-component`) | Même arbre JSX et mêmes props à quelques valeurs près, avec les props à extraire | M |
| ✔ | Bloc JSX répété (fait : `maint-repeated-jsx`) | Structure recopiée entre pages : « extraire un composant » | M |
| | Hook en double | Même enchaînement `useState`, `useEffect` et requête dans plusieurs composants | M |
| | Fonction utilitaire réécrite | Fonction locale équivalente à une fonction de `utils/` | M |
| | Suite de classes CSS répétée | Même longue `className` partout | P |
| | Valeurs hors charte | Couleurs, tailles ou espacements en dur alors que le thème les définit | M |
| | Types en double | Deux interfaces avec les mêmes champs | P |
| | Constantes répétées | Même texte ou nombre magique en plusieurs endroits | P |
| | Inventaire des composants | Qui utilise quoi, composants jamais utilisés, dans le graphe | M |

## 2. Cohérence du projet

| | Feature | Ce qui serait signalé | Taille |
| --- | --- | --- | --- |
| ★ | Front contre back (fait : `bug-api-route`, `bug-api-method`, `bug-api-body` ; routes jamais appelées non signalées) | Route appelée qui n'existe pas, mauvaise méthode, champs envoyés différents des champs lus, route jamais appelée | M |
| | Traductions | Texte en dur au lieu de `t()`, clé absente d'une langue, clé inutilisée | P |
| | Code mort élargi | Exports, fichiers et dépendances de `package.json` jamais utilisés | M |
| | Variables d'environnement | Lues mais absentes de `.env`, ou déclarées et jamais lues | P |
| | Conventions | Nommage et organisation des dossiers, réglables comme l'architecture | M |

## 3. Sécurité

| | Feature | Taille |
| --- | --- | --- |
| ★ | Dépendances vulnérables : `package.json`, NuGet et vcpkg contre une base de failles (accès réseau nécessaire) | M |
| | Droits sur les objets : route `/:id` qui ne vérifie pas que l'objet appartient à l'utilisateur | G |
| | Redirection ouverte, requête serveur vers une URL saisie | M |
| | JWT sans expiration ou sans algorithme imposé, cookie sans `HttpOnly` ni `Secure` | P |
| | Docker et CI : conteneur en root, secrets dans les images ou les pipelines | M |
| | Secrets dans l'historique Git | M |

## 4. Bugs web

| Feature | Taille |
| --- | --- |
| Abonnement sans nettoyage (fait : `bug-effect-cleanup`) : `addEventListener` ou `setInterval` jamais retiré | P |
| `await` en boucle sur des appels qui pourraient être parallèles (fait : `perf-sequential-await`) | P |
| Mutation d'état React (fait : `bug-state-mutation`) : `state.push()`, `.sort()` sur une prop | M |
| Erreur avalée (fait : `bug-swallowed-error`) : `.catch(() => undefined)` sans rien montrer à l'utilisateur | P |
| Analyse avec les types TypeScript (`any` qui se propage, promesse testée comme booléen), avec le compilateur TypeScript | G |

## 5. SQL

| Feature | Taille |
| --- | --- |
| Requête dans une boucle (N+1) (fait : `perf-query-in-loop`) | M |
| `UPDATE` ou `DELETE` sans `WHERE` (fait : `bug-unfiltered-write`) | P |
| Plusieurs écritures liées sans transaction (fait : `bug-missing-transaction`) | M |
| Colonne ou table inconnue du schéma `.sql`, index manquant (fait : `bug-unknown-column` ; tables inconnues et index non faits) | M |

## 6. Confort d'utilisation

| | Feature | Taille |
| --- | --- | --- |
| ★ | Scan des seuls fichiers modifiés (`--diff`) (fait : `scan --diff`), pour la CI et avant un commit | M |
| ★ | Cache par fichier : ne réanalyser que ce qui a changé | M |
| | Regrouper les signalements répétés (un doublon présent dans quatre fichiers) | M |
| | Expliquer un signalement : le chemin de la donnée, étape par étape | M |
| | Marquer « faux positif » depuis l'interface | M |
| | Correction automatique des cas simples (`--fix`) | G |
| | Évolution du score, fichiers à la fois complexes et souvent modifiés | M |
| | Configuration YAML ou TOML | P |

## 7. Intégrations et langages

| Feature | Taille |
| --- | --- |
| Extension VS Code, puis Visual Studio | G |
| Commentaires automatiques sur les pull requests | M |
| Vue et Svelte ; Kotlin, Ruby et Swift par de nouvelles fiches | G |
| Suivi des valeurs pour Python, puis les autres langages du moteur générique | G |

## 8. Analyse dynamique

| Feature | Taille |
| --- | --- |
| Comparer deux profils, avant et après une optimisation | M |
| Nombre d'appels et temps maximal par fonction | G |
| Couverture de tests croisée avec la complexité | M |
