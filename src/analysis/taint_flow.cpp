// Entrées extérieures et secrets suivis d'une fonction à l'autre.
//
// Chaque fonction est d'abord résumée : quels paramètres finissent dans une opération dangereuse,
// lesquels ressortent par le résultat ou par un paramètre de sortie, et si elle renvoie elle-même
// une entrée extérieure. Les résumés dépendent les uns des autres : on les recalcule jusqu'à
// stabilité, puis on signale les endroits où une entrée extérieure rencontre un danger.
#include <array>
#include <map>
#include <set>
#include <unordered_map>

#include "analysis/rules.hpp"

namespace dragon_eyes {

namespace {

/// Ce dont dépend une valeur, une fois les appels remplacés par leur résumé.
struct Dependence {
    bool external = false;
    bool launch = false;  ///< Argument ou variable d'environnement du programme.
    std::string secret;   ///< Nom du premier secret rencontré.
    std::set<unsigned> parameters;

    void add(const Dependence& other) {
        external |= other.external;
        launch |= other.launch;
        if (secret.empty()) secret = other.secret;
        parameters.insert(other.parameters.begin(), other.parameters.end());
    }
    bool operator==(const Dependence&) const = default;
};

struct Danger {
    Location location;
    std::string detail;
    std::string path;  ///< Fonctions traversées avant d'atteindre le danger.
};

struct Summary {
    Dependence result;
    std::vector<Dependence> outputs;
    std::map<unsigned, Danger> dangers;  ///< Par paramètre.
};

using Summaries = std::unordered_map<std::string, Summary>;

/// Origines des valeurs d'une fonction, résumés des fonctions appelées compris.
class Resolver {
public:
    Resolver(const DataFlow& flow, const Summaries& summaries)
        : flow_(flow), summaries_(summaries) {}

    Dependence resolve(const ValueOrigins& origins) {
        Dependence total;
        for (const ValueOrigin& origin : origins) {
            if (origin.kind == ValueOrigin::Kind::External) {
                total.external = true;
            } else if (origin.kind == ValueOrigin::Kind::Launch) {
                total.launch = true;
            } else if (origin.kind == ValueOrigin::Kind::Secret) {
                total.add({false, false, origin.name, {}});
            } else if (origin.kind == ValueOrigin::Kind::Parameter) {
                total.parameters.insert(origin.index);
            } else {
                total.add(resolveCall(origin));
            }
        }
        return total;
    }

private:
    /// Valeur produite par un appel : le résumé de l'appelée, appliqué aux arguments. Ceux-ci ne
    /// dépendent que d'appels antérieurs, la récursion est donc bornée ; sans mémoire, son coût
    /// serait exponentiel quand une même variable traverse beaucoup d'appels.
    Dependence resolveCall(const ValueOrigin& origin) {
        const auto [known, isNew] = known_.try_emplace(origin);
        if (!isNew) return known->second;  // std::map : l'itérateur survit aux insertions.
        const FlowCall& call = flow_.calls.at(origin.call);
        const auto callee = summaries_.find(call.calleeId);
        if (callee == summaries_.end()) return {};
        const auto& [result, outputs, dangers] = callee->second;
        Dependence produced;
        if (origin.kind == ValueOrigin::Kind::Result) {
            produced = result;
        } else if (origin.index < outputs.size()) {
            produced = outputs[origin.index];
        }
        Dependence total{produced.external, produced.launch, produced.secret, {}};
        for (const unsigned parameter : produced.parameters) {
            if (parameter >= call.arguments.size()) continue;
            ValueOrigins earlier;
            for (const ValueOrigin& argument : call.arguments[parameter]) {
                const bool viaCall = argument.kind == ValueOrigin::Kind::Result ||
                                     argument.kind == ValueOrigin::Kind::Output;
                if (!viaCall || argument.call < origin.call) earlier.push_back(argument);
            }
            total.add(resolve(earlier));
        }
        known->second = total;
        return total;
    }

    const DataFlow& flow_;
    const Summaries& summaries_;
    std::map<ValueOrigin, Dependence> known_;
};

/// Une règle par famille d'opérations dangereuses.
struct FlowRule {
    FlowSink::Kind kind;
    const char* id;
    const char* description;
    Severity severity;
    const char* message;  ///< Suivi de l'opération en cause.
    const char* suggestion;
};

constexpr std::array kFlowRules{
    FlowRule{FlowSink::Kind::Value, "security-unvalidated-flow",
             "Entrée utilisateur transmise entre fonctions sans contrôle", Severity::Error,
             "Donnée externe obtenue par une autre fonction, non validée : ",
             "Vérifier bornes et contenu avant usage"},
    FlowRule{FlowSink::Kind::Query, "security-sql-injection",
             "Entrée utilisateur dans le texte d'une requête SQL", Severity::Error,
             "Donnée externe dans le texte d'une requête SQL : ",
             "Écrire la requête avec des « ? » et lier les valeurs (requête préparée)"},
    FlowRule{FlowSink::Kind::Path, "security-path-traversal",
             "Chemin de fichier venu de l'extérieur", Severity::Warning,
             "Chemin venu de l'extérieur, « ../ » permet de sortir du dossier prévu : ",
             "N'accepter qu'un nom sans séparateur, ou vérifier le chemin une fois normalisé"},
    FlowRule{FlowSink::Kind::Log, "security-sensitive-log", "Secret affiché ou journalisé",
             Severity::Error,
             " écrit en clair à l'écran ou dans un journal : ", "Ne pas l'écrire, ou le masquer"},
};

class TaintFlow {
public:
    TaintFlow(const RuleContext& context, const FlowRule& rule) : context_(context), rule_(rule) {
        for (const auto& function : context.project().functions) {
            if (function.isDefinition) functions_.emplace(function.id, &function);
        }
    }

    void run() {
        constexpr int kMaxRounds = 30;  // Profondeur d'appel suivie.
        bool changed = true;
        for (int round = 0; changed && round < kMaxRounds; ++round) {
            changed = false;
            for (const auto& [id, function] : functions_) changed |= summarize(*function);
        }
        for (const auto& function : context_.project().functions) report(function);
    }

private:
    /// Vrai si la valeur rend l'opération dangereuse, sans rien savoir de l'appelant.
    bool isDangerous(const Dependence& value) const {
        switch (rule_.kind) {
            case FlowSink::Kind::Log: return !value.secret.empty();
            // Qui lance le programme peut déjà ouvrir les fichiers qu'il veut.
            case FlowSink::Kind::Path: return value.external;
            case FlowSink::Kind::Value:
            case FlowSink::Kind::Query: break;
        }
        return value.external || value.launch;
    }

    std::string subjectOf(const Dependence& value) const {
        return value.secret.empty() || rule_.kind != FlowSink::Kind::Log
                   ? std::string{}
                   : "« " + value.secret + " »";
    }

    const Summary* summaryOf(const std::string& id) const {
        const auto summary = summaries_.find(id);
        return summary == summaries_.end() ? nullptr : &summary->second;
    }

    /// Arguments qui atteignent un danger dans la fonction appelée. `visit` renvoie faux pour
    /// passer à l'appel suivant.
    template <typename Visit>
    void visitDangers(const DataFlow& flow, Resolver& resolver, const Visit& visit) const {
        for (const FlowCall& call : flow.calls) {
            const Summary* callee = summaryOf(call.calleeId);
            if (callee == nullptr) continue;
            for (const auto& [index, danger] : callee->dangers) {
                if (index >= call.arguments.size()) continue;
                if (!visit(call, danger, resolver.resolve(call.arguments[index]))) break;
            }
        }
    }

    /// Vrai si le résumé a changé.
    bool summarize(const FunctionInfo& function) {
        const DataFlow& flow = function.flow;
        Resolver resolver(flow, summaries_);
        Summary summary;
        summary.result = resolver.resolve(flow.result);
        for (const auto& output : flow.outputs) summary.outputs.push_back(resolver.resolve(output));
        for (const FlowSink& sink : flow.sinks) {
            if (sink.kind != rule_.kind) continue;
            const Dependence value = resolver.resolve(sink.origins);
            if (isDangerous(value)) continue;  // Signalé ici, inutile de l'être chez l'appelant.
            for (const unsigned parameter : value.parameters) {
                summary.dangers.try_emplace(parameter, Danger{sink.location, sink.detail, {}});
            }
        }
        visitDangers(flow, resolver,
                     [&](const FlowCall& call, const Danger& danger, const Dependence& value) {
                         if (isDangerous(value)) return true;
                         for (const unsigned parameter : value.parameters) {
                             Danger inherited = danger;
                             inherited.path = nameOf(call.calleeId) + "() > " + danger.path;
                             summary.dangers.try_emplace(parameter, std::move(inherited));
                         }
                         return true;
                     });
        Summary& known = summaries_[function.id];
        const bool changed = known.result != summary.result || known.outputs != summary.outputs ||
                             known.dangers.size() != summary.dangers.size();
        known = std::move(summary);
        return changed;
    }

    std::string nameOf(const std::string& id) const {
        const auto function = functions_.find(id);
        return function == functions_.end() ? "?" : function->second->qualifiedName;
    }

    void report(const FunctionInfo& function) const {
        const DataFlow& flow = function.flow;
        Resolver resolver(flow, summaries_);
        for (const FlowSink& sink : flow.sinks) {
            if (sink.kind != rule_.kind) continue;
            const Dependence value = resolver.resolve(sink.origins);
            if (!isDangerous(value)) continue;
            context_.report(sink.location, subjectOf(value) + rule_.message + sink.detail,
                            rule_.suggestion, function.id);
        }
        visitDangers(flow, resolver,
                     [&](const FlowCall& call, const Danger& danger, const Dependence& value) {
                         if (!isDangerous(value)) return true;
                         reportCall(function, call, danger, value);
                         return false;  // Un seul signalement par appel.
                     });
    }

    void reportCall(const FunctionInfo& function, const FlowCall& call, const Danger& danger,
                    const Dependence& value) const {
        std::string through = danger.path;
        if (!through.empty()) through = ", via " + through.substr(0, through.size() - 3);
        std::string subject = subjectOf(value);
        if (subject.empty()) subject = "Donnée externe non validée";
        context_.report(call.location,
                        subject + " : arrive dans " + nameOf(call.calleeId) + "()" + through +
                            " : " + danger.detail + " (" + danger.location.file + ":" +
                            std::to_string(danger.location.line) + ")",
                        rule_.suggestion, function.id);
    }

    const RuleContext& context_;
    const FlowRule& rule_;
    std::map<std::string, const FunctionInfo*> functions_;
    Summaries summaries_;
};

}  // namespace

void addTaintFlowRules(RuleSet& rules) {
    for (const FlowRule& rule : kFlowRules) {
        addRule(rules, {rule.id, rule.description, Category::Security, rule.severity},
                [&rule](const RuleContext& context) { TaintFlow(context, rule).run(); });
    }
}

}  // namespace dragon_eyes
