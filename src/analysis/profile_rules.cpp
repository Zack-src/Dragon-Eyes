// Constats tirés d'une exécution réelle (`dragon-eyes profile` et `sanitize`).
#include <algorithm>
#include <cmath>
#include <set>

#include "analysis/rules.hpp"

namespace dragon_eyes {

namespace {

const StackFrame* firstProjectFrame(const std::vector<StackFrame>& stack) {
    const auto frame =
        std::ranges::find_if(stack, [](const StackFrame& f) { return !f.functionId.empty(); });
    return frame == stack.end() ? nullptr : &*frame;
}

void crashRule(const RuleContext& context) {
    for (const Crash& crash : context.project().profile.crashes) {
        const StackFrame* frame = firstProjectFrame(crash.stack);
        if (frame == nullptr) continue;
        context.report({frame->file, frame->line, 1},
                       "Plantage constaté à l'exécution : " + crash.kind +
                           (crash.detail.empty() ? "" : ", " + crash.detail),
                       "Voir la pile complète dans l'onglet Profil", frame->functionId);
    }
}

/// Où signaler l'erreur : la première fonction du projet, dans la première pile qui en contient.
const StackFrame* placeOf(const SanitizerFinding& finding) {
    for (const SanitizerStack& stack : finding.stacks) {
        if (const StackFrame* frame = firstProjectFrame(stack.frames)) return frame;
    }
    return nullptr;
}

/// Autres endroits en cause : là où la mémoire a été libérée, l'accès concurrent...
std::string otherPlaces(const SanitizerFinding& finding) {
    std::string text;
    for (const SanitizerStack& stack : finding.stacks) {
        const StackFrame* frame = firstProjectFrame(stack.frames);
        if (stack.title.empty() || frame == nullptr) continue;
        text += ". " + stack.title + " : " + frame->function + "() (" + frame->file + ":" +
                std::to_string(frame->line) + ")";
    }
    return text;
}

/// Une règle par sorte d'erreur, pour pouvoir les régler séparément.
void reportFindings(const RuleContext& context, const std::set<std::string>& tools,
                    const char* suggestion) {
    for (const SanitizerFinding& finding : context.project().sanitizer.findings) {
        const StackFrame* frame = placeOf(finding);
        if (frame == nullptr || !tools.contains(finding.tool)) continue;
        std::string message = "Constaté à l'exécution : " + finding.message;
        if (!finding.detail.empty()) message += " (" + finding.detail + ")";
        context.report({frame->file, frame->line, 1}, message + otherPlaces(finding), suggestion,
                       frame->functionId);
    }
}

void runtimeLeakRule(const RuleContext& context) {
    reportFindings(context, {"LeakSanitizer"},
                   "Confier la mémoire à un conteneur ou à std::unique_ptr");
    const Profile& profile = context.project().profile;
    // Arrêté en cours de route, le programme n'a pas eu l'occasion de libérer.
    if (profile.stopped || !profile.crashes.empty()) return;
    const double minimum = context.number("bytes", 1);
    for (const AllocationSite& site : profile.allocationSites) {
        const StackFrame* frame = firstProjectFrame(site.stack);
        if (frame == nullptr || site.liveCount == 0 ||
            static_cast<double>(site.liveBytes) < minimum) {
            continue;
        }
        context.report({frame->file, frame->line, 1},
                       std::to_string(site.liveCount) + " allocation(s) jamais libérée(s), " +
                           std::to_string(site.liveBytes) + " octets, constaté à l'exécution",
                       "Confier la mémoire à un conteneur ou à std::unique_ptr", frame->functionId);
    }
}

void hotFunctionRule(const RuleContext& context) {
    const Profile& profile = context.project().profile;
    const double threshold = context.number("percent", 25);
    constexpr double kMinimumMs = 50;  // En dessous, la mesure n'est pas significative.
    if (profile.cpuMs < kMinimumMs) return;
    for (const ProfiledFunction& function : profile.functions) {
        const double percent = 100.0 * function.selfMs / profile.cpuMs;
        if (function.functionId.empty() || percent < threshold) continue;
        context.report(
            {function.file, function.line, 1},
            function.name + " consomme " + std::to_string(static_cast<int>(std::lround(percent))) +
                " % du temps processeur mesuré",
            "Optimiser ici en priorité : le reste aura peu d'effet", function.functionId);
    }
}

}  // namespace

void addProfileRules(RuleSet& rules) {
    using enum Category;
    using enum Severity;
    addRule(rules, {"bug-runtime-crash", "Plantage constaté par profile", Bug, Error}, crashRule);
    addRule(rules, {"bug-runtime-memory", "Erreur mémoire constatée par sanitize", Bug, Error},
            [](const RuleContext& context) {
                reportFindings(context, {"AddressSanitizer", "MemorySanitizer"},
                               "Voir les piles complètes dans l'onglet Profil");
            });
    addRule(rules, {"bug-runtime-race", "Accès concurrents constatés par sanitize", Bug, Error},
            [](const RuleContext& context) {
                reportFindings(context, {"ThreadSanitizer"},
                               "Protéger la donnée par un verrou, ou la rendre std::atomic");
            });
    addRule(rules,
            {"bug-runtime-undefined", "Comportement indéfini constaté par sanitize", Bug, Error},
            [](const RuleContext& context) {
                reportFindings(context, {"UndefinedBehaviorSanitizer"},
                               "Contrôler la valeur avant l'opération");
            });
    addRule(rules, {"bug-runtime-leak", "Fuite constatée par profile ou sanitize", Bug, Warning},
            runtimeLeakRule);
    addRule(rules, {"perf-hot-function", "Point chaud constaté par profile", Performance, Info},
            hotFunctionRule);
}

}  // namespace dragon_eyes
