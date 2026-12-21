# Écrire un plugin

Un plugin est une bibliothèque partagée (`.dll`, `.so`) qui enregistre des règles et des
exporteurs. Il ne dépend que des en-têtes de `include/dragon_eyes/`.

```cpp
#include <dragon_eyes/plugin.hpp>

class NoTodoInName final : public dragon_eyes::Rule {
public:
    dragon_eyes::RuleInfo info() const override {
        return {"team-no-todo", "Fonction provisoire",
                dragon_eyes::Category::Maintainability, dragon_eyes::Severity::Warning};
    }
    void run(const dragon_eyes::RuleContext& context) const override {
        for (const auto& function : context.project().functions) {
            if (function.name.find("todo") == std::string::npos) continue;
            context.report(function.location, function.qualifiedName + " est provisoire",
                           "Terminer ou supprimer la fonction", function.id);
        }
    }
};

DRAGON_EYES_PLUGIN(registry) { registry.addRule(std::make_unique<NoTodoInName>()); }
```

- `context.project()` donne accès à tout le modèle (`model.hpp`).
- `context.number("cle", defaut)` lit un seuil que l'utilisateur peut changer dans
  `dragon-eyes.json`.
- `context.source(fichier)` renvoie le texte d'un fichier.
- Un `Exporter` ajoute un format : `name()` devient la valeur de `--format`.

## Charger un plugin

```console
dragon-eyes scan . --plugin mon_plugin.dll
```

Les bibliothèques du dossier `plugins/` placé à côté de l'exécutable sont chargées
automatiquement. Un plugin exécute du code avec vos droits : n'en charger que de confiance. Pour
cette raison, `dragon-eyes.json` ne peut pas en demander.

## Compatibilité

Des objets C++ traversent la frontière : le plugin doit utiliser le même compilateur et la même
configuration (Debug ou Release) que Dragon-Eyes. C'est vérifié au chargement, avec un message
clair en cas d'écart.
