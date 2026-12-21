#include "report/exporters.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <set>

#include "report/profile_report.hpp"
#include "report/serialization.hpp"
#include "util/files.hpp"

using nlohmann::json;

namespace dragon_eyes {

/// Généré par CMake à partir de resources/report.html.
extern const unsigned char kReportTemplate[];
extern const std::size_t kReportTemplateSize;

namespace {

std::string dump(const json& document, int indent) {
    return document.dump(indent, ' ', false, json::error_handler_t::replace);
}

class JsonExporter final : public Exporter {
public:
    std::string name() const override { return "json"; }
    void write(const Project& project, std::ostream& out) const override {
        out << dump(projectToJson(project), 2) << '\n';
    }
};

class DotExporter final : public Exporter {
public:
    std::string name() const override { return "dot"; }
    void write(const Project& project, std::ostream& out) const override {
        writeDot(buildGraph(project), out);
    }
};

class TextExporter final : public Exporter {
public:
    std::string name() const override { return "text"; }
    void write(const Project& project, std::ostream& out) const override {
        writeText(project, out, false);
    }
};

/// SARIF 2.1.0 : reconnu par GitHub, GitLab, Visual Studio et VS Code.
class SarifExporter final : public Exporter {
public:
    explicit SarifExporter(const RuleSet& rules) : rules_(rules) {}
    std::string name() const override { return "sarif"; }

    void write(const Project& project, std::ostream& out) const override {
        json rules = json::array();
        for (const auto& rule : rules_) {
            const RuleInfo info = rule->info();
            rules.push_back({{"id", info.id},
                             {"shortDescription", {{"text", info.description}}},
                             {"defaultConfiguration", {{"level", level(info.severity)}}},
                             {"properties", {{"tags", tags(info)}}}});
        }
        json results = json::array();
        for (const Issue& issue : project.issues) results.push_back(result(issue));
        const json document = {{"$schema", "https://json.schemastore.org/sarif-2.1.0.json"},
                               {"version", "2.1.0"},
                               {"runs", json::array({{{"tool",
                                                       {{"driver",
                                                         {{"name", "Dragon-Eyes"},
                                                          {"version", DRAGON_EYES_VERSION},
                                                          {"rules", std::move(rules)}}}}},
                                                      {"columnKind", "utf16CodeUnits"},
                                                      {"results", std::move(results)}}})}};
        out << dump(document, 2) << '\n';
    }

private:
    /// GitHub reconnaît les étiquettes de la forme « external/cwe/cwe-78 ».
    static json tags(const RuleInfo& info) {
        json result = json::array({toString(info.category)});
        for (const auto& reference : info.references) {
            const bool isCwe = reference.starts_with("CWE-");
            result.push_back(isCwe ? "external/cwe/" + lowercase(reference) : reference);
        }
        return result;
    }

    static const char* level(Severity severity) {
        return severity == Severity::Info ? "note" : toString(severity);
    }

    static std::string encodeUri(const std::string& path) {
        std::string uri;
        for (const char c : path) {
            const auto byte = static_cast<unsigned char>(c);
            const bool plain = (byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z') ||
                               (byte >= 'a' && byte <= 'z') ||
                               std::string_view("/-_.~+").find(c) != std::string_view::npos;
            if (plain) {
                uri += c;
            } else {
                constexpr std::string_view digits = "0123456789ABCDEF";
                uri += '%';
                uri += digits[byte >> 4U];
                uri += digits[byte & 15U];
            }
        }
        return uri;
    }

    static json result(const Issue& issue) {
        const std::string text =
            issue.suggestion.empty() ? issue.message : issue.message + ". " + issue.suggestion;
        return {{"ruleId", issue.ruleId},
                {"baselineState", issue.known ? "unchanged" : "new"},
                {"level", level(issue.severity)},
                {"message", {{"text", text}}},
                {"locations",
                 json::array({{{"physicalLocation",
                                {{"artifactLocation", {{"uri", encodeUri(issue.location.file)}}},
                                 {"region",
                                  {{"startLine", std::max(1U, issue.location.line)},
                                   {"startColumn", std::max(1U, issue.location.column)}}}}}}})}};
    }

    const RuleSet& rules_;
};

/// Interface graphique : une page autonome, sans aucune ressource réseau.
class HtmlExporter final : public Exporter {
public:
    std::string name() const override { return "html"; }

    void write(const Project& project, std::ostream& out) const override {
        constexpr std::string_view marker = "/*DRAGON_EYES_DATA*/null";
        const std::string page(reinterpret_cast<const char*>(kReportTemplate), kReportTemplateSize);
        const auto at = page.find(marker);
        out << page.substr(0, at) << escapeForScript(dump(payload(project), -1))
            << page.substr(at + marker.size());
    }

private:
    /// Le code analysé peut contenir « </script> » : aucun chevron ne doit subsister.
    static std::string escapeForScript(const std::string& text) {
        std::string escaped;
        escaped.reserve(text.size());
        for (const char c : text) {
            if (c == '<') {
                escaped += "\\u003c";
            } else {
                escaped += c;
            }
        }
        return escaped;
    }

    static std::string excerpt(const std::string& source, unsigned line) {
        std::size_t start = 0;
        for (unsigned i = 1; i < line && start != std::string::npos; ++i) {
            start = source.find('\n', start);
            if (start != std::string::npos) ++start;
        }
        if (start == std::string::npos || line == 0) return {};
        constexpr std::size_t kMaxLength = 200;
        const auto end = std::min(source.find('\n', start), source.size());
        return trim(std::string_view(source).substr(start, std::min(end - start, kMaxLength)));
    }

    static json payload(const Project& project) {
        const SourceCache sources(fromUtf8(project.root));
        // Un rapport se partage : aucune règle ne doit y citer une ligne contenant un secret.
        std::set<std::pair<std::string, unsigned>> secrets;
        for (const Issue& issue : project.issues) {
            if (issue.ruleId == "security-hardcoded-secret") {
                secrets.emplace(issue.location.file, issue.location.line);
            }
        }
        json issues = json::array();
        std::map<std::string, std::vector<Issue>> byFile;
        for (const Issue& issue : project.issues) {
            byFile[issue.location.file].push_back(issue);
            issues.push_back(
                {{"rule", issue.ruleId},
                 {"severity", toString(issue.severity)},
                 {"category", toString(issue.category)},
                 {"file", issue.location.file},
                 {"line", issue.location.line},
                 {"message", issue.message},
                 {"suggestion", issue.suggestion},
                 {"references", issue.references},
                 {"known", issue.known},
                 {"code", secrets.contains({issue.location.file, issue.location.line})
                              ? std::string{}
                              : excerpt(sources.get(issue.location.file), issue.location.line)}});
        }
        json files = json::array();
        for (const FileInfo& file : project.files) {
            files.push_back({{"path", file.path},
                             {"code", file.codeLines},
                             {"comments", file.commentLines},
                             {"score", computeScore(byFile[file.path], file.codeLines)}});
        }
        json functions = json::array();
        for (const FunctionInfo& function : project.functions) {
            if (!function.isDefinition) continue;
            functions.push_back({{"name", function.qualifiedName},
                                 {"file", function.location.file},
                                 {"line", function.location.line},
                                 {"lines", function.metrics.lines},
                                 {"cyclomatic", function.metrics.cyclomatic},
                                 {"cognitive", function.metrics.cognitive},
                                 {"nesting", function.metrics.maxNesting},
                                 {"parameters", function.parameters.size()}});
        }
        json commits = json::array();
        for (const Commit& commit : project.commits) {
            commits.push_back({{"hash", commit.hash},
                               {"date", commit.date},
                               {"author", commit.author},
                               {"subject", commit.subject},
                               {"files", commit.files}});
        }
        return {
            {"name", project.name},
            {"root", project.root},
            {"version", DRAGON_EYES_VERSION},
            {"score", project.score},
            {"classes", project.classes.size()},
            {"issues", std::move(issues)},
            {"files", std::move(files)},
            {"functions", std::move(functions)},
            {"commits", std::move(commits)},
            {"headerCosts", headerCostsToJson(project)},
            {"profile", profilePayload(project)},
            {"sanitizer", project.sanitizer.program.empty() ? json(nullptr)
                                                            : sanitizerToJson(project.sanitizer)},
            {"graphs",
             {{"file", graphToJson(buildGraph(project, {GraphLevel::File, false, {}}))},
              {"class", graphToJson(buildGraph(project, {GraphLevel::Class, false, {}}))},
              {"symbol", graphToJson(buildGraph(project, {GraphLevel::Symbol, false, {}}))}}}};
    }
};

std::string quoted(const std::string& text) {
    std::string result = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') result += '\\';
        result += c == '\n' ? ' ' : c;
    }
    return result + "\"";
}

struct SeverityStyle {
    const char* label;
    const char* color;
};

/// Première entrée CWE, entre crochets.
std::string standards(const Issue& issue) {
    const auto cwe = std::ranges::find_if(
        issue.references, [](const auto& reference) { return reference.starts_with("CWE-"); });
    return cwe == issue.references.end() ? "" : " [" + *cwe + "]";
}

void writeHeaderCosts(const Project& project, std::ostream& out) {
    if (project.headerCosts.empty()) return;
    constexpr std::size_t kShown = 15;
    out << "En-têtes les plus coûteux à compiler (temps cumulé, unités, moyenne)\n";
    for (std::size_t i = 0; i < std::min(kShown, project.headerCosts.size()); ++i) {
        const HeaderCost& cost = project.headerCosts[i];
        std::array<char, 64> numbers{};
        std::snprintf(numbers.data(), numbers.size(), "%9.0f ms %5u %7.0f ms  ", cost.totalMs,
                      cost.units, cost.totalMs / std::max(1U, cost.units));
        out << numbers.data() << cost.name << '\n';
    }
    out << '\n';
}

SeverityStyle styleOf(Severity severity) {
    switch (severity) {
        case Severity::Error: return {"erreur", "\x1b[31m"};
        case Severity::Warning: return {"alerte", "\x1b[33m"};
        case Severity::Info: return {"conseil", "\x1b[36m"};
    }
    return {"", ""};
}

}  // namespace

ExporterSet builtinExporters(const RuleSet& rules) {
    ExporterSet exporters;
    exporters.push_back(std::make_unique<TextExporter>());
    exporters.push_back(std::make_unique<JsonExporter>());
    exporters.push_back(std::make_unique<HtmlExporter>());
    exporters.push_back(std::make_unique<SarifExporter>(rules));
    exporters.push_back(std::make_unique<DotExporter>());
    return exporters;
}

void writeDot(const Graph& graph, std::ostream& out) {
    static const std::map<NodeKind, const char*> shapes{{NodeKind::File, "note"},
                                                        {NodeKind::Class, "box"},
                                                        {NodeKind::Function, "ellipse"},
                                                        {NodeKind::Global, "diamond"}};
    static const std::map<EdgeKind, const char*> styles{
        {EdgeKind::Include, "color=\"#257de0\""},
        {EdgeKind::Call, "color=\"#f47230\""},
        {EdgeKind::Inherit, "color=\"#008a17\", arrowhead=empty"},
        {EdgeKind::Compose, "color=\"#6a4ce2\", dir=both, arrowtail=diamond, arrowhead=none"},
        {EdgeKind::GlobalUse, "color=\"#ec4647\", style=dashed"}};
    out << "digraph dragon_eyes {\n"
           "  rankdir=LR;\n"
           "  node [fontname=\"Segoe UI\", style=filled, fillcolor=\"#f2f2f2\"];\n";
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const Node& node = graph.nodes[i];
        const char* fill = node.errors > 0     ? ", fillcolor=\"#f5b5b5\""
                           : node.warnings > 0 ? ", fillcolor=\"#fde2a4\""
                                               : "";
        out << "  n" << i << " [label=" << quoted(node.label) << ", shape=" << shapes.at(node.kind)
            << fill << "];\n";
    }
    for (const Edge& edge : graph.edges) {
        out << "  n" << edge.from << " -> n" << edge.to << " [" << styles.at(edge.kind);
        if (edge.weight > 1) out << ", label=\"" << edge.weight << '"';
        out << "];\n";
    }
    out << "}\n";
}

void writeText(const Project& project, std::ostream& out, bool colors) {
    const auto paint = [&](const char* code, const std::string& text) {
        return colors ? code + text + "\x1b[0m" : text;
    };
    std::array<std::size_t, 3> counts{};
    std::map<std::string, std::vector<const Issue*>> byFile;
    std::size_t known = 0;
    for (const Issue& issue : project.issues) {
        if (issue.known) {
            ++known;
            continue;
        }
        ++counts[static_cast<std::size_t>(issue.severity)];
        byFile[issue.location.file].push_back(&issue);
    }
    for (auto& [file, issues] : byFile) {
        std::ranges::stable_sort(issues, {}, [](const Issue* i) { return i->location.line; });
        out << paint("\x1b[1m", file) << '\n';
        for (const Issue* issue : issues) {
            const SeverityStyle style = styleOf(issue->severity);
            out << "  " << file << ':' << issue->location.line << "  "
                << paint(style.color, style.label) << "  " << issue->message << "  "
                << paint("\x1b[2m", issue->ruleId + standards(*issue)) << '\n';
            if (!issue->suggestion.empty()) out << "      -> " << issue->suggestion << '\n';
        }
        out << '\n';
    }
    writeHeaderCosts(project, out);
    unsigned codeLines = 0;
    for (const FileInfo& file : project.files) codeLines += file.codeLines;
    const auto definitions = std::ranges::count_if(project.functions, &FunctionInfo::isDefinition);
    std::array<char, 16> score{};
    std::snprintf(score.data(), score.size(), "%.1f", project.score);
    out << paint("\x1b[1m", project.name) << " : " << project.files.size() << " fichiers, "
        << codeLines << " lignes de code, " << definitions << " fonctions, "
        << project.classes.size() << " classes\n"
        << "Score " << paint("\x1b[1m", std::string(score.data()) + "/100") << " : " << counts[2]
        << " erreur(s), " << counts[1] << " alerte(s), " << counts[0] << " conseil(s)\n";
    if (known > 0) {
        out << known << " problème(s) déjà connu(s), masqué(s) mais comptés dans le score "
            << "(--no-baseline pour les voir)\n";
    }
}

}  // namespace dragon_eyes
