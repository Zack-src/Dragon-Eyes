// Plugin d'exemple : une règle et un exporteur.
//
//   dragon-eyes scan . --plugin build/release/examples/dragon_eyes_example_plugin.dll
//   dragon-eyes export --format=csv --plugin <...>
#include <dragon_eyes/plugin.hpp>

namespace {

using namespace dragon_eyes;

/// Signale les fichiers peu commentés.
class CommentDensityRule final : public Rule {
public:
    RuleInfo info() const override {
        return {"example-comment-density", "Fichier peu commenté", Category::Maintainability,
                Severity::Info};
    }

    void run(const RuleContext& context) const override {
        // Surchargeables : "rules": {"example-comment-density": {"percent": 10}}
        const double percent = context.number("percent", 5);
        const double minimumLines = context.number("minimumLines", 100);
        for (const FileInfo& file : context.project().files) {
            if (file.codeLines < minimumLines) continue;
            const double density = 100.0 * file.commentLines / file.codeLines;
            if (density >= percent) continue;
            context.report({file.path, 1, 1},
                           std::to_string(file.commentLines) + " lignes de commentaire pour " +
                               std::to_string(file.codeLines) + " lignes de code",
                           "Documenter les choix qui ne se lisent pas dans le code");
        }
    }
};

/// Export tabulaire, à ouvrir dans un tableur.
class CsvExporter final : public Exporter {
public:
    std::string name() const override { return "csv"; }

    void write(const Project& project, std::ostream& out) const override {
        out << "file,line,rule,message\n";
        for (const Issue& issue : project.issues) {
            out << quote(issue.location.file) << ',' << issue.location.line << ','
                << quote(issue.ruleId) << ',' << quote(issue.message) << '\n';
        }
    }

private:
    static std::string quote(const std::string& text) {
        std::string result = "\"";
        // Un tableur exécuterait une cellule commençant par = + - ou @.
        if (!text.empty() && std::string("=+-@").find(text.front()) != std::string::npos) {
            result += '\'';
        }
        for (const char c : text) {
            if (c == '"') result += '"';
            result += c;
        }
        return result + "\"";
    }
};

}  // namespace

DRAGON_EYES_PLUGIN(registry) {
    registry.addRule(std::make_unique<CommentDensityRule>());
    registry.addExporter(std::make_unique<CsvExporter>());
}
