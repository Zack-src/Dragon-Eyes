#include "analysis/engine.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

#include "util/files.hpp"
#include "util/lexer.hpp"
#include "web/web_lexer.hpp"

namespace dragon_eyes {

namespace {

/// Commentaires `// dragon-eyes-ignore[: règle, règle]`, valables pour leur ligne, ou pour
/// la suivante s'ils occupent seuls la leur.
class Suppressions {
public:
    explicit Suppressions(const SourceCache& sources) : sources_(sources) {}

    bool covers(const Issue& issue) {
        const auto [file, inserted] = files_.try_emplace(issue.location.file);
        if (inserted) file->second = read(issue.location.file, sources_.get(issue.location.file));
        const auto entry = file->second.find(issue.location.line);
        if (entry == file->second.end()) return false;
        const std::string& rules = entry->second;
        // Sans nom de règle, tout est ignoré ; le texte sert alors de justification.
        static const std::set<std::string> prefixes{"security-", "bug-", "perf-", "maint-",
                                                    "style-"};
        const bool selective = std::ranges::any_of(prefixes, [&](const std::string& prefix) {
            return rules.find(prefix) != std::string::npos;
        });
        return !selective || rules.find(issue.ruleId) != std::string::npos;
    }

private:
    using Lines = std::map<unsigned, std::string>;

    static Lines read(const std::string& path, const std::string& source) {
        constexpr std::string_view marker = "dragon-eyes-ignore";
        Lines lines;
        if (source.find(marker) == std::string::npos) return lines;
        const LexedFile lexed = lexFile(path, source);
        std::set<unsigned> codeLines;
        for (const Token& token : lexed.tokens) codeLines.insert(token.line);
        for (const Comment& comment : lexed.comments) {
            const auto at = comment.text.find(marker);
            if (at == std::string_view::npos) continue;
            const std::string rules(comment.text.substr(at + marker.size()));
            const bool alone = !codeLines.contains(comment.line);
            lines[alone ? comment.endLine + 1 : comment.line] = rules;
        }
        return lines;
    }

    const SourceCache& sources_;
    std::map<std::string, Lines> files_;
};

}  // namespace

namespace {

void dropEchoes(std::vector<Issue>& issues) {
    constexpr std::string_view kProven = "security-sql-injection";
    std::set<std::pair<std::string, unsigned>> proven;
    for (const Issue& issue : issues) {
        if (issue.ruleId == kProven) proven.emplace(issue.location.file, issue.location.line);
    }
    std::set<std::pair<std::string, unsigned>> said;
    std::erase_if(issues, [&](const Issue& issue) {
        const std::pair<std::string, unsigned> place{issue.location.file, issue.location.line};
        if (issue.ruleId == "security-sql-concat") return proven.contains(place);
        return issue.ruleId == kProven && !said.insert(place).second;
    });
}

}  // namespace

double computeScore(const std::vector<Issue>& issues, unsigned codeLines) {
    double penalty = 0.0;
    for (const Issue& issue : issues) {
        switch (issue.severity) {
            case Severity::Error: penalty += 10.0; break;
            case Severity::Warning: penalty += 3.0; break;
            case Severity::Info: penalty += 0.5; break;
        }
    }
    // Décroissance exponentielle de la densité : ~37 pour 100 points de pénalité par millier
    // de lignes. Le plancher évite qu'un petit fichier soit condamné par une seule alerte.
    constexpr double kMinimumSize = 0.2;
    const double size = std::max(codeLines / 1000.0, kMinimumSize);
    return std::round(1000.0 * std::exp(-penalty / size / 100.0)) / 10.0;
}

void analyze(Project& project, const RuleSet& rules, const Config& config) {
    const SourceCache sources(fromUtf8(project.root));
    Suppressions suppressions(sources);
    std::vector<Issue> issues;
    project.layers = config.layers;

    for (const auto& rule : rules) {
        const RuleInfo info = rule->info();
        const RuleSettings* settings = config.rule(info.id);
        if (settings != nullptr && !settings->enabled) continue;
        const RuleContext context(
            project, info,
            [&](Issue issue) {
                if (settings != nullptr && settings->severity) issue.severity = *settings->severity;
                if (issue.severity < config.minSeverity || suppressions.covers(issue)) return;
                issues.push_back(std::move(issue));
            },
            [settings](const std::string& key, double fallback) {
                if (settings == nullptr) return fallback;
                const auto it = settings->numbers.find(key);
                return it == settings->numbers.end() ? fallback : it->second;
            },
            [&](const std::string& file) -> const std::string& { return sources.get(file); });
        try {
            rule->run(context);
        } catch (const std::exception& error) {
            throw std::runtime_error("la règle " + info.id + " a échoué : " + error.what());
        }
    }
    dropEchoes(issues);
    std::ranges::stable_sort(issues, [](const Issue& a, const Issue& b) {
        return std::tie(b.severity, a.location.file, a.location.line, a.location.column, a.ruleId) <
               std::tie(a.severity, b.location.file, b.location.line, b.location.column, b.ruleId);
    });
    // Deux lectures d'un même fichier (projets d'une solution) disent la même chose.
    const auto repeated = std::ranges::unique(issues, [](const Issue& a, const Issue& b) {
        return std::tie(a.location.file, a.location.line, a.location.column, a.ruleId, a.message) ==
               std::tie(b.location.file, b.location.line, b.location.column, b.ruleId, b.message);
    });
    issues.erase(repeated.begin(), repeated.end());
    project.issues = std::move(issues);

    unsigned codeLines = 0;
    for (const FileInfo& file : project.files) codeLines += file.codeLines;
    project.score = computeScore(project.issues, codeLines);
}

}  // namespace dragon_eyes
