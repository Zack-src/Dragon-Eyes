#include "project/changes.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <stdexcept>

#include "util/files.hpp"
#include "util/process.hpp"

namespace dragon_eyes {

namespace {

/// Lance git dans `folder`, sans shell. La configuration du dépôt ne peut pas lui faire exécuter
/// un moniteur de fichiers.
ProcessResult runGit(const std::filesystem::path& folder, const std::vector<std::string>& arguments,
                     bool captureStderr = false) {
    const auto git = findProgram("git");
    if (!git) throw std::runtime_error("git introuvable : --diff en a besoin");
    std::vector<std::string> command{toUtf8(*git),          "-C", toUtf8(folder),       "-c",
                                     "core.quotePath=false", "-c", "core.fsmonitor=false"};
    command.insert(command.end(), arguments.begin(), arguments.end());
    auto result = runProcess(command, captureStderr);
    if (!result) throw std::runtime_error("git n'a pas pu être lancé");
    return std::move(*result);
}

std::string outputOf(const std::filesystem::path& root, const std::vector<std::string>& arguments) {
    ProcessResult result = runGit(root, arguments);
    if (result.exitCode != 0) {
        throw std::runtime_error("git " + arguments.front() + " a échoué dans " + toUtf8(root));
    }
    return std::move(result.output);
}

std::vector<std::string> diffCommand(const std::string& commit, std::vector<std::string> options) {
    std::vector<std::string> command{"diff",          "--no-ext-diff", "--no-textconv",
                                     "--no-renames",  "--no-color",    "--relative"};
    command.insert(command.end(), options.begin(), options.end());
    command.insert(command.end(), {commit, "--", "."});
    return command;
}

/// « @@ -a,b +c,d @@ » : lignes c à c+d-1. Une suppression pure touche les deux lignes qui
/// l'entourent.
std::optional<LineRange> hunkRange(std::string_view header) {
    const auto plus = header.find('+');
    if (plus == std::string_view::npos) return std::nullopt;
    const char* const end = header.data() + header.size();
    unsigned first = 0;
    unsigned count = 1;
    const auto start = std::from_chars(header.data() + plus + 1, end, first);
    if (start.ec != std::errc{}) return std::nullopt;
    if (start.ptr != end && *start.ptr == ',') std::from_chars(start.ptr + 1, end, count);
    return LineRange{first, count == 0 ? first + 1 : first + count - 1};
}

/// Ajoute aux fichiers déjà connus les lignes que décrit un diff sans contexte. Un nom que git
/// met entre guillemets n'est pas reconnu : le fichier reste entier.
void readHunks(std::string_view patch, Changes& changes) {
    constexpr std::string_view kNewFile = "+++ b/";
    std::vector<LineRange>* current = nullptr;
    bool inHeader = false;  // Une ligne ajoutée peut elle aussi commencer par « +++ ».
    for (const std::string_view line : split(patch, '\n')) {
        if (line.starts_with("diff --git ")) {
            inHeader = true;
            current = nullptr;
        } else if (inHeader && line.starts_with(kNewFile)) {
            std::string_view name = line.substr(kNewFile.size());
            if (name.ends_with('\t')) name.remove_suffix(1);  // Nom contenant une espace.
            const auto file = changes.find(std::string(name));
            if (file != changes.end()) current = &file->second;
        } else if (line.starts_with("@@ ")) {
            inHeader = false;
            const auto range = hunkRange(line);
            if (current != nullptr && range) current->push_back(*range);
        }
    }
}

bool touches(const std::vector<LineRange>& ranges, unsigned first, unsigned last) {
    return std::ranges::any_of(ranges, [&](const LineRange& range) {
        return range.first <= last && first <= range.second;
    });
}

/// Fonctions par fichier, pour juger un endroit à l'échelle de celle qui le contient.
class Scope {
public:
    Scope(const Project& project, const Changes& changes) : changes_(changes) {
        for (const FunctionInfo& function : project.functions) {
            if (function.isDefinition) functions_[function.location.file].push_back(&function);
        }
    }

    /// Faux seulement pour un fichier intact, ou une ligne intacte d'une fonction intacte.
    bool concerns(const std::string& file, unsigned line) const {
        const auto change = changes_.find(file);
        if (change == changes_.end()) return false;
        const auto& ranges = change->second;
        if (ranges.empty() || touches(ranges, line, line)) return true;
        const FunctionInfo* function = enclosing(file, line);
        return function == nullptr || touches(ranges, function->location.line, function->endLine);
    }

    /// Un doublon ou un flux cite l'autre endroit sous la forme « (fichier:ligne) ».
    bool cites(const std::string& message) const {
        return std::ranges::any_of(changes_, [&](const auto& change) {
            const std::string opening = "(" + change.first + ":";
            for (auto at = message.find(opening); at != std::string::npos;
                 at = message.find(opening, at + 1)) {
                unsigned line = 0;
                const char* const digits = message.data() + at + opening.size();
                std::from_chars(digits, message.data() + message.size(), line);
                if (line > 0 && concerns(change.first, line)) return true;
            }
            return false;
        });
    }

private:
    /// La plus petite fonction qui contient la ligne.
    const FunctionInfo* enclosing(const std::string& file, unsigned line) const {
        const auto functions = functions_.find(file);
        if (functions == functions_.end()) return nullptr;
        const FunctionInfo* best = nullptr;
        for (const FunctionInfo* function : functions->second) {
            if (line < function->location.line || line > function->endLine) continue;
            if (best == nullptr || function->endLine - function->location.line <
                                       best->endLine - best->location.line) {
                best = function;
            }
        }
        return best;
    }

    const Changes& changes_;
    std::map<std::string, std::vector<const FunctionInfo*>> functions_;
};

}  // namespace

std::string resolveReference(const std::filesystem::path& folder, const std::string& reference) {
    // git la prendrait pour une option.
    if (reference.empty() || reference.starts_with('-')) {
        throw std::runtime_error("référence Git refusée « " + reference + " »");
    }
    const ProcessResult inside = runGit(folder, {"rev-parse", "--is-inside-work-tree"}, true);
    if (inside.exitCode != 0 || trim(inside.output) != "true") {
        throw std::runtime_error("--diff demande un dépôt Git : " + toUtf8(folder) + " (git : " +
                                 trim(inside.output) + ")");
    }
    const ProcessResult commit = runGit(
        folder, {"rev-parse", "--verify", "--quiet", "--end-of-options", reference + "^{commit}"});
    if (commit.exitCode != 0) {
        throw std::runtime_error("référence Git inconnue « " + reference +
                                 " » (dépôt sans commit ou clone partiel ?)");
    }
    return trim(commit.output);
}

Changes readChanges(const std::filesystem::path& root, const std::string& commit) {
    Changes changes;
    const auto add = [&](const std::string& list) {
        for (const std::string_view name : split(list, '\0')) {
            if (!name.empty()) changes.try_emplace(std::string(name));
        }
    };
    add(outputOf(root, diffCommand(commit, {"--name-only", "-z"})));
    readHunks(outputOf(root, diffCommand(commit, {"--unified=0", "--inter-hunk-context=0",
                                                  "--src-prefix=a/", "--dst-prefix=b/"})),
              changes);
    // Après le diff : un fichier non suivi n'a pas de lignes, il compte en entier.
    add(outputOf(root, {"ls-files", "--others", "--exclude-standard", "-z", "--", "."}));
    return changes;
}

std::size_t keepChanged(Project& project, const Changes& changes) {
    const Scope scope(project, changes);
    return std::erase_if(project.issues, [&](const Issue& issue) {
        return !scope.concerns(issue.location.file, issue.location.line) &&
               !scope.cites(issue.message);
    });
}

}  // namespace dragon_eyes
