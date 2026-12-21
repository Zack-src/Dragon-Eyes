// Fabriques des familles de règles intégrées.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "analysis/engine.hpp"

namespace dragon_eyes {

/// Règle définie par une simple fonction.
class LambdaRule final : public Rule {
public:
    using Body = std::function<void(const RuleContext&)>;
    LambdaRule(RuleInfo info, Body body) : info_(std::move(info)), body_(std::move(body)) {}
    RuleInfo info() const override { return info_; }
    void run(const RuleContext& context) const override { body_(context); }

private:
    RuleInfo info_;
    Body body_;
};

/// Avertissement de clang pour [[nodiscard]], traité par bug-ignored-result.
inline constexpr const char* kUnusedResultFlag = "-Wunused-result";
/// Idem, traité par maint-unused-field.
inline constexpr const char* kUnusedFieldFlag = "-Wunused-private-field";

/// Test, exemple ou outil annexe, d'après son chemin.
bool isAuxiliary(const std::string& file);

/// Entrées CWE et CERT couvertes par une règle intégrée.
std::vector<std::string> standardsOf(const std::string& ruleId);

inline void addRule(RuleSet& rules, RuleInfo info, LambdaRule::Body body) {
    info.references = standardsOf(info.id);
    rules.push_back(std::make_unique<LambdaRule>(std::move(info), std::move(body)));
}

/// Chaque fait du projet, avec la fonction qui le porte (vide au niveau d'un fichier).
template <typename Visit>
void forEachFact(const Project& project, const Visit& visit) {
    for (const auto& function : project.functions) {
        for (const auto& fact : function.facts) visit(fact, function.id);
    }
    for (const auto& file : project.files) {
        for (const auto& fact : file.facts) visit(fact, std::string{});
    }
}

void addFactRules(RuleSet& rules);        ///< Une règle par construction repérée dans l'AST.
void addComponentRules(RuleSet& rules);   ///< Composants React réécrits à la main.
void addCompilerRules(RuleSet& rules);    ///< Diagnostics de clang, regroupés par thème.
void addStructureRules(RuleSet& rules);   ///< Métriques, classes, dépendances.
void addDuplicationRule(RuleSet& rules);  ///< Code copié-collé.
void addTaintFlowRules(RuleSet& rules);   ///< Entrées et secrets suivis entre fonctions.
void addConcurrencyRules(RuleSet& rules);
void addDeadCodeRule(RuleSet& rules);
void addUnusedFieldRule(RuleSet& rules);
void addIncludeRules(RuleSet& rules);   ///< Inclusions inutiles, architecture.
void addPracticeRules(RuleSet& rules);  ///< Cryptographie, TLS, résultats ignorés.
void addSecretRule(RuleSet& rules);
void addSchemaRules(RuleSet& rules);  ///< Requêtes face aux unicités du schéma.
void addAccountRules(RuleSet& rules);  ///< Jetons, codes et champs sensibles, d'après les requêtes.
void addQueryRules(RuleSet& rules);    ///< Exécution des requêtes : filtres, boucles, transactions.
void addProfileRules(RuleSet& rules);  ///< Constats de `profile` et `sanitize`.

}  // namespace dragon_eyes
