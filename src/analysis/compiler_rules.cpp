// Diagnostics de clang, regroupés dans des règles thématiques configurables.
#include <algorithm>
#include <vector>

#include "analysis/rules.hpp"

namespace dragon_eyes {

namespace {

struct Theme {
    RuleInfo info;
    std::vector<std::string> flags;  ///< Option exacte, ou préfixe terminé par '*'.
    std::string suggestion;
};

bool matches(const Theme& theme, const std::string& flag) {
    return std::ranges::any_of(theme.flags, [&](const std::string& pattern) {
        return pattern.ends_with('*') ? flag.starts_with(pattern.substr(0, pattern.size() - 1))
                                      : flag == pattern;
    });
}

/// Du plus précis au plus large : le premier thème qui correspond l'emporte.
const std::vector<Theme>& themes() {
    using enum Category;
    using enum Severity;
    static const std::vector<Theme> list{
        {{"bug-uninitialized-variable", "Variable lue avant initialisation", Bug, Error},
         {"-Wuninitialized", "-Wsometimes-uninitialized", "-Wconditional-uninitialized",
          "-Wuninitialized-const-reference", "core.uninitialized.*", "core.UndefinedBinary*",
          "core.CallAndMessage"},
         "Initialiser la variable à sa déclaration"},
        {{"bug-null-dereference", "Déréférencement possible d'un pointeur nul", Bug, Error},
         {"-Wnull-dereference", "-Wnonnull", "core.NullDereference", "core.NonNullParamChecker",
          "unix.cstring.NullArg"},
         "Tester le pointeur avant usage, ou exprimer la non-nullité par une référence"},
        {{"bug-resource-misuse", "Fuite ou mauvaise libération trouvée par clang", Bug, Error},
         {"-Wmismatched-new-delete", "-Wdelete-*", "unix.Malloc*", "unix.MismatchedDeallocator",
          "cplusplus.NewDelete*", "unix.Stream", "cplusplus.InnerPointer"},
         "Confier la ressource à un objet RAII"},
        {{"security-format-nonliteral", "Chaîne de format invérifiable", Security, Info},
         {"-Wformat-nonliteral"},
         "Annoter la fonction avec __attribute__((format)), ou utiliser std::format()"},
        {{"security-format-string", "Chaîne de format non maîtrisée", Security, Error},
         {"-Wformat", "-Wformat-*"},
         "Utiliser un format littéral, ex. printf(\"%s\", texte)"},
        {{"security-dangerous-comparison", "Comparaison signé / non signé", Security, Warning},
         {"-Wsign-compare", "-Wenum-compare*"},
         "Uniformiser les types, ou utiliser std::cmp_less() et apparentées"},
        {{"security-narrowing", "Conversion tronquant la valeur", Security, Info},
         {"-Wshorten-64-to-32", "-Wconstant-conversion", "-Wliteral-conversion",
          "-Wc++11-narrowing"},
         "Vérifier que la valeur tient dans le type cible"},
        {{"security-analyzer", "Faille signalée par l'analyseur statique de clang", Security,
          Error},
         {"security.*", "alpha.security.*"},
         "Corriger d'après le diagnostic de clang"},
        {{"bug-float-equality", "Comparaison exacte de flottants", Bug, Warning},
         {"-Wfloat-equal"},
         "Comparer avec une tolérance"},
        {{"bug-logic", "Expression suspecte", Bug, Warning},
         {"-Wparentheses*",
          "-Wtautological-*",
          "-Wlogical-*",
          "-Wbitwise-*",
          "-Wself-*",
          "-Wunreachable-*",
          "-Wdangling*",
          "-Wreturn-*",
          "-Wimplicit-fallthrough",
          "-Winfinite-recursion",
          "-Wfor-loop-analysis",
          "-Wunused-value",
          "-Wunused-comparison",
          "-Wunsequenced",
          "-Wsizeof-*",
          "-Wstring-*",
          "-Warray-bounds*",
          "-Wdivision-by-zero",
          "-Wswitch",
          "core.*",
          "deadcode.*",
          "cplusplus.*",
          "unix.*"},
         "Vérifier l'intention de cette expression"},
        {{"perf-range-loop", "Copie ou déplacement inutile", Performance, Warning},
         {"-Wrange-loop-*", "-Wpessimizing-move", "-Wredundant-move"},
         "Utiliser une référence du type exact, ou const auto&"},
        {{"maint-unused", "Code inutilisé", Maintainability, Info},
         {"-Wunused-*"},
         "Supprimer, ou marquer [[maybe_unused]]"},
        {{"style-missing-override", "override manquant", Style, Info},
         {"-Wsuggest-override", "-Winconsistent-missing-*"},
         "Ajouter override"},
        {{"maint-compiler-warning", "Autre avertissement de clang", Maintainability, Info},
         {"*"},
         "Voir la documentation de l'avertissement clang"},
    };
    return list;
}

}  // namespace

void addCompilerRules(RuleSet& rules) {
    for (const Theme& theme : themes()) {
        addRule(rules, theme.info, [&theme](const RuleContext& context) {
            for (const auto& diagnostic : context.project().diagnostics) {
                if (diagnostic.flag == kUnusedResultFlag || diagnostic.flag == kUnusedFieldFlag) {
                    continue;  // Traités par des règles plus complètes.
                }
                const auto owner = std::ranges::find_if(themes(), [&](const Theme& candidate) {
                    return matches(candidate, diagnostic.flag);
                });
                if (owner == themes().end() || &*owner != &theme) continue;
                const std::string suffix =
                    diagnostic.flag.empty() ? "" : " [" + diagnostic.flag + "]";
                context.report(diagnostic.location, diagnostic.message + suffix, theme.suggestion);
            }
        });
    }
}

}  // namespace dragon_eyes
