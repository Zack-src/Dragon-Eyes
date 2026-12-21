// Règles de conception : complexité, classes, en-têtes et dépendances.
#include <algorithm>
#include <map>
#include <numeric>
#include <set>
#include <unordered_map>

#include "analysis/rules.hpp"
#include "graph/graph.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// Conseil d'extraction fondé sur le plus gros bloc imbriqué de la fonction.
std::string extractionAdvice(const Metrics& metrics, const std::string& fallback) {
    constexpr unsigned kWorthwhile = 5;
    const unsigned size = metrics.largestBlockEnd - metrics.largestBlockStart;
    if (metrics.largestBlockStart == 0 || size < kWorthwhile) return fallback;
    return "Extraire en fonction le bloc des lignes " + std::to_string(metrics.largestBlockStart) +
           " à " + std::to_string(metrics.largestBlockEnd);
}

using Measure = unsigned (*)(const FunctionInfo&);

/// « describe(...) » regroupe des tests : sa longueur est celle de la suite.
bool isTestSuite(const FunctionInfo& function) {
    return function.name.starts_with("describe(") || function.name.starts_with("describe.");
}

void addMetricRule(RuleSet& rules, RuleInfo info, int defaultThreshold, Measure measure,
                   const std::string& label, const std::string& fallback) {
    addRule(rules, std::move(info), [=](const RuleContext& context) {
        const auto threshold = static_cast<unsigned>(context.number("threshold", defaultThreshold));
        for (const auto& function : context.project().functions) {
            const unsigned value = measure(function);
            if (!function.isDefinition || value <= threshold || isTestSuite(function)) continue;
            context.report(function.location,
                           function.qualifiedName + " : " + label + " " + std::to_string(value) +
                               " (seuil " + std::to_string(threshold) + ")",
                           extractionAdvice(function.metrics, fallback), function.id);
        }
    });
}

void tooManyParametersRule(const RuleContext& context) {
    const auto threshold = static_cast<std::size_t>(context.number("threshold", 6));
    for (const auto& function : context.project().functions) {
        if (!function.isDefinition || function.parameters.size() <= threshold) continue;
        context.report(function.location,
                       function.qualifiedName + " : " + std::to_string(function.parameters.size()) +
                           " paramètres (seuil " + std::to_string(threshold) + ")",
                       "Regrouper les paramètres liés dans une structure", function.id);
    }
}

void largeClassRule(const RuleContext& context) {
    const double maxMethods = context.number("methods", 25);
    const double maxFields = context.number("fields", 20);
    for (const auto& info : context.project().classes) {
        const auto methods = static_cast<double>(info.methodIds.size());
        // Un simple agrégat de données peut avoir beaucoup de champs sans trop « faire ».
        const bool manyFields =
            static_cast<double>(info.fields.size()) > maxFields && info.methodIds.size() > 3;
        if (methods <= maxMethods && !manyFields) continue;
        context.report(info.location,
                       info.qualifiedName + " : " + std::to_string(info.methodIds.size()) +
                           " méthodes et " + std::to_string(info.fields.size()) + " champs",
                       "Répartir les responsabilités entre plusieurs classes", info.id);
    }
}

using FunctionMap = std::unordered_map<std::string, const FunctionInfo*>;

/// LCOM4 : nombre de groupes de méthodes qui ne partagent ni champ ni appel.
std::size_t countCohesionGroups(const ClassInfo& info, const FunctionMap& functions) {
    std::vector<const FunctionInfo*> methods;
    for (const auto& id : info.methodIds) {
        const auto it = functions.find(id);
        if (it == functions.end() || !it->second->isDefinition) continue;
        const FunctionInfo* method = it->second;
        if (!method->isConstructor && !method->isDestructor && !method->isStatic) {
            methods.push_back(method);
        }
    }
    std::vector<std::size_t> parent(methods.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto root = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::unordered_map<std::string, std::size_t> owner;  // Champ ou méthode -> représentant.
    for (std::size_t i = 0; i < methods.size(); ++i) owner.emplace(methods[i]->id, i);
    for (std::size_t i = 0; i < methods.size(); ++i) {
        for (const auto& field : methods[i]->fieldsUsed) {
            parent[root(i)] = root(owner.try_emplace(field, i).first->second);
        }
        for (const auto& call : methods[i]->calls) {
            const auto sibling = owner.find(call.calleeId);
            if (sibling != owner.end()) parent[root(i)] = root(sibling->second);
        }
    }
    // Un accesseur isolé ou une méthode sans état ne constitue pas une responsabilité.
    std::map<std::size_t, std::size_t> sizes;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        if (!methods[i]->fieldsUsed.empty()) ++sizes[root(i)];
    }
    return static_cast<std::size_t>(
        std::ranges::count_if(sizes, [](const auto& group) { return group.second > 1; }));
}

void cohesionRule(const RuleContext& context) {
    const auto maxGroups = static_cast<std::size_t>(context.number("groups", 1));
    const auto minMethods = static_cast<std::size_t>(context.number("minMethods", 6));
    FunctionMap functions;
    for (const auto& function : context.project().functions) {
        functions.emplace(function.id, &function);
    }
    for (const auto& info : context.project().classes) {
        if (info.methodIds.size() < minMethods) continue;
        const std::size_t groups = countCohesionGroups(info, functions);
        if (groups <= maxGroups) continue;
        context.report(info.location,
                       info.qualifiedName + " : " + std::to_string(groups) +
                           " groupes de méthodes sans donnée commune",
                       "Chaque groupe est une responsabilité : envisager une classe par groupe",
                       info.id);
    }
}

void virtualDestructorRule(const RuleContext& context) {
    for (const auto& info : context.project().classes) {
        if (!info.hasVirtualMethods || info.hasVirtualDestructor || info.hasNonPublicDestructor) {
            continue;
        }
        context.report(
            info.location,
            info.qualifiedName + " a des méthodes virtuelles mais pas de destructeur virtuel",
            "Ajouter virtual ~" + info.name + "() = default;", info.id);
    }
}

bool releasesResource(const FunctionInfo& function) {
    return std::ranges::any_of(
               function.facts,
               [](const Fact& fact) { return fact.kind == FactKind::ManualDelete; }) ||
           std::ranges::any_of(function.calls, [](const Call& call) {
               return call.external && (call.calleeName == "free" || call.calleeName == "fclose");
           });
}

void ruleOfFiveRule(const RuleContext& context) {
    std::set<std::string> owners;  // Classes dont le destructeur libère une ressource.
    for (const auto& function : context.project().functions) {
        if (function.isDestructor && releasesResource(function)) owners.insert(function.classId);
    }
    for (const auto& info : context.project().classes) {
        const bool ownsPointer = std::ranges::any_of(info.fields, &Field::isRawPointer);
        const bool copyHandled = info.hasCopyConstructor && info.hasCopyAssignment;
        if (!owners.contains(info.id) || !ownsPointer || copyHandled) continue;
        context.report(info.location,
                       info.qualifiedName +
                           " libère un pointeur mais garde la copie "
                           "implicite : risque de double libération",
                       "Définir ou supprimer (= delete) la copie, ou utiliser std::unique_ptr",
                       info.id);
    }
}

void multipleInheritanceRule(const RuleContext& context) {
    std::unordered_map<std::string, const ClassInfo*> classes;
    for (const auto& info : context.project().classes) classes.emplace(info.id, &info);
    for (const auto& info : context.project().classes) {
        // Implémenter plusieurs interfaces pures est sans risque.
        const auto concrete = std::ranges::count_if(info.bases, [&](const BaseClass& base) {
            const auto it = classes.find(base.id);
            return it != classes.end() && (!it->second->isAbstract || !it->second->fields.empty());
        });
        if (concrete < 2) continue;
        context.report(
            info.location,
            info.qualifiedName + " hérite de " + std::to_string(concrete) + " classes concrètes",
            "Préférer la composition", info.id);
    }
}

void structPaddingRule(const RuleContext& context) {
    const double minimumBytes = context.number("bytes", 8);
    const double minimumPercent = context.number("percent", 20);
    for (const auto& info : context.project().classes) {
        const unsigned saved = info.size - info.packedSize;
        if (saved < minimumBytes || saved * 100.0 < minimumPercent * info.size) continue;
        context.report(info.location,
                       info.qualifiedName + " occupe " + std::to_string(info.size) + " octets, " +
                           std::to_string(info.packedSize) + " suffiraient",
                       "Déclarer les champs du plus au moins aligné : pointeurs et double d'abord, "
                       "bool et char à la fin. Utile si les instances sont nombreuses",
                       info.id);
    }
}

void mutableGlobalRule(const RuleContext& context) {
    std::unordered_map<std::string, std::set<std::string>> writers;
    for (const auto& function : context.project().functions) {
        for (const auto& use : function.globals) {
            if (use.write) writers[use.globalId].insert(function.qualifiedName);
        }
    }
    for (const auto& global : context.project().globals) {
        const auto it = writers.find(global.id);
        const bool testing = isAuxiliary(global.location.file);
        if (global.isConst || testing || it == writers.end()) continue;
        context.report(global.location,
                       "Variable globale « " + global.qualifiedName + " » modifiée par " +
                           std::to_string(it->second.size()) + " fonction(s), dont " +
                           *it->second.begin(),
                       "Passer l'état en paramètre ou l'encapsuler dans une classe");
    }
}

void includeGuardRule(const RuleContext& context) {
    for (const auto& file : context.project().files) {
        // .inl, .ipp et .tpp sont conçus pour être inclus par un autre en-tête.
        const bool fragment = file.path.ends_with(".inl") || file.path.ends_with(".ipp") ||
                              file.path.ends_with(".tpp");
        if (!file.isHeader || file.hasIncludeGuard || fragment || file.codeLines == 0) continue;
        context.report({file.path, 1, 1}, "En-tête sans protection contre l'inclusion multiple",
                       "Ajouter #pragma once");
    }
}

void missingIncludeRule(const RuleContext& context) {
    for (const auto& file : context.project().files) {
        for (const auto& include : file.includes) {
            if (include.resolved) continue;
            context.report({file.path, include.line, 1},
                           "Inclusion introuvable : " + include.spelling,
                           !isNativeFile(fromUtf8(file.path))
                               ? "Corriger le chemin du module importé"
                               : "Compléter « includes » dans dragon-eyes.json, ou l'option -I");
        }
    }
}

void includeCycleRule(const RuleContext& context) {
    const Graph graph = buildGraph(context.project(), {GraphLevel::File, true, {EdgeKind::Include}});
    for (const auto& cycle : findCycles(graph)) {
        std::string members;
        for (const std::size_t node : cycle) {
            members += (members.empty() ? "" : ", ") + graph.nodes[node].label;
        }
        context.report({graph.nodes[cycle.front()].file, 1, 1},
                       "Inclusions circulaires entre : " + members,
                       !isNativeFile(fromUtf8(graph.nodes[cycle.front()].file))
                           ? "Déplacer ce qui est partagé dans un module à part"
                           : "Casser le cycle avec une déclaration anticipée ou une interface");
    }
}

}  // namespace

void addStructureRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;

    addMetricRule(
        rules, {"maint-complexity", "Complexité cyclomatique excessive", Maintainability, Warning},
        15, [](const FunctionInfo& f) { return f.metrics.cyclomatic; }, "complexité cyclomatique",
        "Découper la fonction, ou remplacer les branches par une table");
    addMetricRule(
        rules,
        {"maint-cognitive-complexity", "Fonction difficile à lire", Maintainability, Warning}, 25,
        [](const FunctionInfo& f) { return f.metrics.cognitive; }, "complexité cognitive",
        "Réduire l'imbrication par des retours anticipés");
    addMetricRule(
        rules, {"maint-deep-nesting", "Imbrication trop profonde", Maintainability, Warning}, 4,
        [](const FunctionInfo& f) { return f.metrics.maxNesting; }, "profondeur d'imbrication",
        "Réduire l'imbrication par des retours anticipés");
    addMetricRule(
        rules, {"maint-long-function", "Fonction trop longue", Maintainability, Warning}, 80,
        [](const FunctionInfo& f) { return f.metrics.lines; }, "nombre de lignes",
        "Découper la fonction par étape");
    addRule(rules, {"maint-too-many-params", "Trop de paramètres", Maintainability, Warning},
            tooManyParametersRule);
    addRule(rules, {"maint-large-class", "Classe trop volumineuse", Maintainability, Warning},
            largeClassRule);
    addRule(
        rules,
        {"maint-low-cohesion", "Classe aux responsabilités multiples", Maintainability, Warning},
        cohesionRule);
    addRule(rules,
            {"maint-multiple-inheritance", "Héritage multiple de classes concrètes",
             Maintainability, Warning},
            multipleInheritanceRule);
    addRule(rules,
            {"maint-mutable-global", "Variable globale modifiable", Maintainability, Warning},
            mutableGlobalRule);
    addRule(rules, {"maint-include-cycle", "Inclusions circulaires", Maintainability, Warning},
            includeCycleRule);
    addRule(rules, {"maint-include-guard", "Garde d'inclusion absente", Maintainability, Warning},
            includeGuardRule);
    addRule(
        rules,
        {"maint-missing-include", "Inclusion non résolue pendant l'analyse", Maintainability, Info},
        missingIncludeRule);
    addRule(rules,
            {"perf-struct-padding", "Champs mal ordonnés, mémoire perdue", Performance, Info},
            structPaddingRule);
    addRule(rules, {"bug-virtual-destructor", "Destructeur non virtuel", Bug, Warning},
            virtualDestructorRule);
    addRule(rules, {"bug-rule-of-five", "Règle des cinq non respectée", Bug, Warning},
            ruleOfFiveRule);
}

RuleSet builtinRules() {
    RuleSet rules;
    addFactRules(rules);
    addComponentRules(rules);
    addCompilerRules(rules);
    addStructureRules(rules);
    addDuplicationRule(rules);
    addTaintFlowRules(rules);
    addConcurrencyRules(rules);
    addDeadCodeRule(rules);
    addUnusedFieldRule(rules);
    addIncludeRules(rules);
    addPracticeRules(rules);
    addSecretRule(rules);
    addSchemaRules(rules);
    addAccountRules(rules);
    addQueryRules(rules);
    addProfileRules(rules);
    return rules;
}

}  // namespace dragon_eyes
