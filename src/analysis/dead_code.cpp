// Fonctions qu'aucun chemin ne peut atteindre depuis les points d'entrée du programme.
#include <algorithm>
#include <array>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "analysis/rules.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

bool isAuxiliary(const std::string& file) {
    const std::string path = lowercase(file);
    return std::ranges::any_of(
        std::array{"test", "example", "demo", "sample", "bench", "contrib", "tutorial"},
        [&](const char* word) { return path.find(word) != std::string::npos; });
}

namespace {

/// Appelées par le langage, la bibliothèque standard ou le système sans mention visible.
bool isCalledImplicitly(const FunctionInfo& function) {
    static const std::set<std::string> names{"main",
                                             "wmain",
                                             "WinMain",
                                             "wWinMain",
                                             "DllMain",
                                             "begin",
                                             "end",
                                             "cbegin",
                                             "cend",
                                             "swap",
                                             "what",
                                             "to_json",
                                             "from_json",
                                             "hash_value",
                                             "get",
                                             "await_ready",
                                             "await_suspend",
                                             "await_resume",
                                             "get_return_object",
                                             "initial_suspend",
                                             "final_suspend",
                                             "return_void",
                                             "return_value",
                                             "unhandled_exception",
                                             "lock",
                                             "unlock",
                                             "try_lock",
                                             "LLVMFuzzerTestOneInput"};
    return function.isConstructor || function.isDestructor ||
           function.name.starts_with("operator") || function.name.starts_with("<deduction") ||
           names.contains(function.name);
}

bool isEntryPoint(const FunctionInfo& function) {
    return function.classId.empty() && (function.name == "main" || function.name == "wmain" ||
                                        function.name == "WinMain" || function.name == "wWinMain");
}

class DeadCode {
public:
    explicit DeadCode(const RuleContext& context) : context_(context) {
        const auto& functions = context.project().functions;
        for (const auto& function : functions) {
            byId_.emplace(function.id, &function);
            byName_[function.name].push_back(&function);
        }
        // Une bibliothèque n'a de main() que dans ses tests ou exemples : tout ce qu'elle expose
        // peut servir ailleurs.
        isLibrary_ = std::ranges::none_of(functions, [](const FunctionInfo& function) {
            return isEntryPoint(function) && !isAuxiliary(function.location.file);
        });
    }

    void run() {
        // Des appels manquent dans les unités qui ne compilent pas : au-delà d'une sur dix, la
        // conclusion ne vaudrait rien.
        const Project& project = context_.project();
        if (project.incompleteUnits * 10 > project.units) return;
        for (const auto& file : context_.project().files) {
            for (const auto& id : file.references) reach(id);
        }
        for (const auto& function : context_.project().functions) {
            const bool exposed = isLibrary_ && !function.isStatic;
            if (function.isReachableFromOutside || isCalledImplicitly(function) || exposed) {
                reach(function.id);
            }
        }
        while (!pending_.empty()) {
            const FunctionInfo* function = pending_.back();
            pending_.pop_back();
            for (const auto& id : function->references) reach(id);
            for (const auto& call : function->calls) reachCall(call);
        }
        report();
    }

private:
    void reach(const std::string& id) {
        const auto function = byId_.find(id);
        if (function != byId_.end() && alive_.insert(id).second) {
            pending_.push_back(function->second);
        }
    }

    void reachCall(const Call& call) {
        if (!call.calleeId.empty()) {
            reach(call.calleeId);
            return;
        }
        // Cible inconnue (template) : toutes les fonctions de ce nom restent possibles.
        const auto candidates =
            byName_.find(call.calleeName.substr(call.calleeName.rfind(':') + 1));
        if (candidates == byName_.end()) return;
        for (const FunctionInfo* candidate : candidates->second) reach(candidate->id);
    }

    void report() const {
        std::unordered_set<std::string> mentioned;
        for (const auto& function : context_.project().functions) {
            for (const auto& id : function.references) {
                if (id != function.id) mentioned.insert(id);
            }
        }
        for (const auto& function : context_.project().functions) {
            if (!function.isDefinition || alive_.contains(function.id)) continue;
            const bool indirect = mentioned.contains(function.id);
            context_.report(function.location,
                            function.qualifiedName +
                                (indirect ? "() n'est appelée que par du code lui-même inutilisé"
                                          : "() n'est jamais appelée"),
                            "Supprimer la fonction, ou l'exporter si elle sert hors du projet",
                            function.id);
        }
    }

    const RuleContext& context_;
    std::unordered_map<std::string, const FunctionInfo*> byId_;
    std::unordered_map<std::string, std::vector<const FunctionInfo*>> byName_;
    std::unordered_set<std::string> alive_;
    std::vector<const FunctionInfo*> pending_;
    bool isLibrary_ = false;
};

}  // namespace

void addDeadCodeRule(RuleSet& rules) {
    addRule(
        rules,
        {"maint-dead-code", "Fonction jamais appelée", Category::Maintainability, Severity::Info},
        [](const RuleContext& context) { DeadCode(context).run(); });
}

}  // namespace dragon_eyes
