// Inclusions inutiles et respect de l'architecture déclarée.
#include <algorithm>
#include <cmath>

#include "analysis/rules.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

/// Coût mesuré par --header-cost, ou chaîne vide.
std::string costOf(const Project& project, const Include& include) {
    const std::string& name = include.target.empty() ? include.spelling : include.target;
    const auto cost = std::ranges::find(project.headerCosts, name, &HeaderCost::name);
    if (cost == project.headerCosts.end() || cost->units == 0) return {};
    const double average = std::round(cost->totalMs / cost->units);
    return average < 1 ? "" : " (environ " + std::to_string(static_cast<int>(average)) + " ms)";
}

void unusedIncludeRule(const RuleContext& context) {
    for (const auto& file : context.project().files) {
        for (const auto& include : file.includes) {
            if (include.used) continue;
            if (!isNativeFile(fromUtf8(file.path))) {
                context.report({file.path, include.line, 1},
                               include.spelling + " : rien de ce qui est importé ne sert ici",
                               "Retirer l'import");
                continue;
            }
            context.report({file.path, include.line, 1},
                           include.spelling + " : rien de cet en-tête ne sert ici" +
                               costOf(context.project(), include),
                           "Retirer l'inclusion, ou l'annoter « // IWYU pragma: keep »");
        }
    }
}

void architectureRule(const RuleContext& context) {
    for (const LayerRule& layer : context.project().layers) {
        for (const auto& file : context.project().files) {
            if (!isExcluded({layer.from}, file.path)) continue;
            for (const auto& include : file.includes) {
                const std::string& target =
                    include.target.empty() ? include.spelling : include.target;
                // Un module qui s'inclut lui-même reste libre, même si le motif est large.
                const bool internal = isExcluded({layer.from}, target);
                if (internal || !isExcluded(layer.forbid, target)) continue;
                context.report({file.path, include.line, 1},
                               "« " + layer.from + " » ne doit pas dépendre de « " + target + " »" +
                                   (layer.reason.empty() ? "" : " : " + layer.reason),
                               "Inverser la dépendance, par exemple avec une interface");
            }
        }
    }
}

}  // namespace

void addIncludeRules(RuleSet& rules) {
    addRule(
        rules,
        {"maint-unused-include", "Inclusion inutile", Category::Maintainability, Severity::Info},
        unusedIncludeRule);
    addRule(rules,
            {"maint-architecture", "Dépendance interdite par l'architecture",
             Category::Maintainability, Severity::Error},
            architectureRule);
}

}  // namespace dragon_eyes
