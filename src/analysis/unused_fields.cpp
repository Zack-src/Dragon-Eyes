// Champs privés que rien ne lit.
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "analysis/rules.hpp"
#include "util/files.hpp"
#include "util/lexer.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

using Line = std::pair<std::string, unsigned>;

/// Place réservée, imposée par un format ou un alignement.
bool isPadding(const std::string& name) {
    const std::string lower = lowercase(name);
    return std::ranges::any_of(
        std::array{"pad", "reserved", "unused", "dummy"},
        [&](const char* word) { return lower.find(word) != std::string::npos; });
}

class UnusedFields {
public:
    explicit UnusedFields(const RuleContext& context) : context_(context) {
        for (const auto& function : context.project().functions) {
            functions_.emplace(function.id, &function);
            read_.insert(function.fieldsRead.begin(), function.fieldsRead.end());
            for (const FieldWrite& write : function.fieldWrites) {
                writes_[write.fieldId].emplace(write.location.file, write.location.line);
            }
        }
    }

    void run() {
        const Project& project = context_.project();
        // Comme pour le code mort : des lectures manquent dans les unités qui ne compilent pas.
        if (project.incompleteUnits * 10 <= project.units) {
            for (const auto& info : project.classes) check(info);
        }
        // Champs d'un type laissé de côté ici, mais que clang sait inutiles.
        for (const auto& diagnostic : project.diagnostics) {
            if (diagnostic.flag != kUnusedFieldFlag) continue;
            const Line line{diagnostic.location.file, diagnostic.location.line};
            if (!reported_.insert(line).second) continue;
            context_.report(diagnostic.location, diagnostic.message, "Supprimer le champ");
        }
    }

private:
    void check(const ClassInfo& info) {
        if (info.isTemplate || info.hasDefaultedComparison) return;
        std::set<std::string> files{info.location.file};
        for (const auto& id : info.methodIds) {
            const auto method = functions_.find(id);
            // Définie hors du projet, elle lit peut-être le champ.
            if (method == functions_.end() || !method->second->isDefinition) return;
            files.insert(method->second->location.file);
        }
        for (const Field& field : info.fields) {
            const bool candidate = field.isPrivate && field.isPlainValue && !field.name.empty() &&
                                   !isPadding(field.name) && !read_.contains(field.id);
            if (!candidate || isMentionedElsewhere(field, files)) continue;
            reported_.emplace(field.location.file, field.location.line);
            const char* problem = writes_.contains(field.id) ? " reçoit une valeur que rien ne lit"
                                                             : " n'est jamais utilisé";
            context_.report(field.location, info.name + "::" + field.name + problem,
                            "Supprimer le champ, ou lire la valeur là où elle manque", info.id);
        }
    }

    /// Mention que l'AST n'explique pas : code réservé à un autre système, macro, template.
    bool isMentionedElsewhere(const Field& field, const std::set<std::string>& files) {
        std::set<Line> explained;
        if (const auto writes = writes_.find(field.id); writes != writes_.end()) {
            explained = writes->second;
        }
        explained.emplace(field.location.file, field.location.line);
        return std::ranges::any_of(files, [&](const std::string& file) {
            const Mentions& mentions = mentionsIn(file);
            const auto lines = mentions.find(field.name);
            return lines != mentions.end() &&
                   std::ranges::any_of(lines->second, [&](unsigned line) {
                       return !explained.contains({file, line});
                   });
        });
    }

    /// Identifiant -> lignes où il apparaît.
    using Mentions = std::unordered_map<std::string_view, std::set<unsigned>>;

    const Mentions& mentionsIn(const std::string& file) {
        const auto [entry, isNew] = mentions_.try_emplace(file);
        if (isNew) {
            const LexedFile lexed = lexFile(file, context_.source(file));
            for (const Token& token : lexed.tokens) {
                if (token.kind == TokenKind::Identifier) {
                    entry->second[token.text].insert(token.line);
                }
            }
        }
        return entry->second;
    }

    const RuleContext& context_;
    std::unordered_map<std::string, const FunctionInfo*> functions_;
    std::unordered_set<std::string> read_;
    std::unordered_map<std::string, std::set<Line>> writes_;
    std::map<std::string, Mentions> mentions_;
    std::set<Line> reported_;
};

}  // namespace

void addUnusedFieldRule(RuleSet& rules) {
    addRule(
        rules,
        {"maint-unused-field", "Champ privé jamais lu", Category::Maintainability, Severity::Info},
        [](const RuleContext& context) { UnusedFields(context).run(); });
}

}  // namespace dragon_eyes
