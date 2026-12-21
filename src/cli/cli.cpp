#include "cli/cli.hpp"

#include <algorithm>
#include <iostream>
#include <map>
#include <sstream>

#include "analysis/engine.hpp"
#include "cli/options.hpp"
#include "generic/generic_parser.hpp"
#include "graph/graph.hpp"
#include "parser/parser.hpp"
#include "plugin/plugin_loader.hpp"
#include "profile/builder.hpp"
#include "profile/sanitizer.hpp"
#include "project/changes.hpp"
#include "project/history.hpp"
#include "project/loader.hpp"
#include "project/schema.hpp"
#include "report/baseline.hpp"
#include "report/exporters.hpp"
#include "report/profile_report.hpp"
#include "report/sanitizer_report.hpp"
#include "report/serialization.hpp"
#include "util/files.hpp"
#include "util/process.hpp"
#include "web/web_parser.hpp"

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

bool isTerminal(int descriptor) {
#ifdef _WIN32
    return _isatty(descriptor) != 0;
#else
    return isatty(descriptor) != 0;
#endif
}

constexpr int kStdout = 1;
constexpr int kStderr = 2;

constexpr const char* kHelp = R"(Dragon-Eyes : analyse de projets C, C++, JavaScript, TypeScript et Python

Utilisation : dragon-eyes <commande> [chemin] [options]

Commandes
  scan [chemin]     Analyse un projet et affiche les problèmes
  graph [chemin]    Écrit le graphe de dépendances
  export [chemin]   Exporte les résultats dans un format donné
  gui [chemin]      Ouvre l'interface graphique dans le navigateur
  profile <programme> [-- arguments]
                    Exécute un programme compilé et mesure temps, allocations, fils, plantages
  sanitize <programme> [-- arguments]
                    Exécute un programme compilé avec -fsanitize et rattache ses erreurs au code
  baseline [chemin] Accepte les problèmes actuels : les prochains scans ne montrent que les nouveaux
  rules             Liste les règles disponibles
  help, version

Chemin : dossier, .sln, .slnx, .vcxproj, compile_commands.json, Makefile ou fichier source
(C, C++, .js, .jsx, .ts, .tsx, .py).
Sans chemin, graph, export et gui reprennent le dernier scan lancé depuis ce dossier.

Analyse
  --deep                 Ajoute l'exécution symbolique de clang (fuites, pointeurs nuls ; lent)
  --header-cost          Mesure le temps de compilation de chaque en-tête
  --config <fichier>     Configuration (défaut : dragon-eyes.json à la racine du projet)
  --configuration <nom>  Configuration Visual Studio (défaut : Debug)
  --platform <nom>       Plateforme Visual Studio (défaut : x64)
  --std <norme>          Norme du langage, ex. c++20
  -I <dossier>, -D <macro>[=valeur]
  --exclude <motif>      Chemins à ignorer, ex. "tests/**"
  --plugin <fichier>     Charge un plugin (règles, exporteurs)
  -j, --jobs <n>         Analyses simultanées
  --no-cache             N'enregistre pas le résultat dans .dragon-eyes/

Résultats
  --format <format>      text, json, html, sarif, dot, ou format d'un plugin
  -o, --output <fichier> Écrit dans un fichier plutôt que sur la sortie standard
  --min-severity <niv>   Masque ce qui est en dessous de info, warning ou error
  --fail-on <niv>        Code de sortie 1 si un nouveau problème atteint ce niveau (CI)
  --no-baseline          Montre aussi les problèmes acceptés par baseline
  --diff [référence]     scan : ne montre que ce qui concerne les changements depuis une
                         référence Git (défaut : HEAD, le travail non commité)
  -q, --quiet            Masque la progression

Profil et sanitize (le programme est réellement exécuté, avec vos droits)
  --project <chemin>     Sources du programme (défaut : dernier scan, sinon dossier courant)
  --duration <secondes>  Arrête le programme après ce délai
  --no-allocations       Ne suit pas les allocations (mesure plus légère)

Graphe
  --level <niveau>       file (défaut), class ou symbol
  --include-only, --calls-only, --inheritance-only, --globals-only (cumulables)
)";

/// État partagé par les commandes : règles et exporteurs, plugins compris.
class Application {
public:
    Application(const Options& options) : options_(options), rules_(builtinRules()) {
        exporters_ = builtinExporters(rules_);
        for (const auto& plugin : installedPlugins()) loadPlugin(plugin, rules_, exporters_);
        for (const auto& plugin : options_.plugins) {
            loadPlugin(fromUtf8(plugin), rules_, exporters_);
        }
    }

    int scan() {
        const Exporter* exporter = options_.format.empty() ? nullptr : &findExporter();
        const std::string path = options_.path.empty() ? "." : options_.path;
        // Vérifiée avant l'analyse, qui peut être longue.
        const std::string commit = options_.diff ? diffCommit(path) : std::string();
        Project project = analyzePath(path);
        if (options_.diff) restrictToChanges(project, commit);
        if (exporter != nullptr || !options_.output.empty()) {
            emit([&](std::ostream& out) {
                if (exporter != nullptr) {
                    exporter->write(project, out);
                } else {
                    writeText(project, out, false);
                }
            });
        } else {
            writeText(project, std::cout, isTerminal(kStdout));
        }
        return verdict(project);
    }

    int graph() {
        const std::string format = options_.format.empty() ? "dot" : options_.format;
        if (format != "dot" && format != "json") {
            throw UsageError("graph accepte --format=dot ou json (html : commande gui)");
        }
        const Project project = resolveProject();
        const Graph graph = buildGraph(project, options_.graph);
        emit([&](std::ostream& out) {
            if (format == "dot") {
                writeDot(graph, out);
            } else {
                out << graphToJson(graph).dump(2, ' ', false,
                                               nlohmann::json::error_handler_t::replace)
                    << '\n';
            }
        });
        return kSuccess;
    }

    int exportResults() {
        const Exporter& exporter = findExporter();
        const Project project = resolveProject();
        emit([&](std::ostream& out) { exporter.write(project, out); });
        return verdict(project);
    }

    int gui() {
        options_.format = "html";
        if (options_.output.empty()) {
            options_.output = toUtf8(cachePath().parent_path() / "report.html");
        }
        const int result = exportResults();
        if (!options_.noOpen && !openInBrowser(normalized(fromUtf8(options_.output)))) {
            std::cerr << "Navigateur introuvable, ouvrir le fichier manuellement.\n";
        }
        return result;
    }

    /// Avec sanitize, seule commande qui exécute du code de l'utilisateur.
    int profile() {
        CaptureOptions capture;
        capture.command = programCommand();
        capture.durationSeconds = options_.duration;
        capture.allocations = !options_.noAllocations;

        Project project = profiledProject();
        std::cout.flush();
        project.profile = buildProfile(captureProgram(capture), capture, project);
        return finishRun(project, [&](std::ostream& out, bool colors) {
            writeProfile(project.profile, out, colors);
        });
    }

    int sanitize() {
        const std::vector<std::string> command = programCommand();
        Project project = profiledProject();
        std::cout.flush();
        project.sanitizer = runSanitized(command, options_.duration, project);
        return finishRun(project, [&](std::ostream& out, bool colors) {
            writeSanitizer(project.sanitizer, out, colors);
        });
    }

    int baseline() {
        options_.noBaseline = true;  // L'ancienne référence est remplacée, pas complétée.
        const Project project = analyzePath(options_.path.empty() ? "." : options_.path);
        const std::string file = toUtf8(baselinePath(project));
        if (!writeBaseline(project)) throw std::runtime_error("écriture impossible : " + file);
        std::cout << project.issues.size() << " problème(s) accepté(s) dans " << file
                  << "\nÀ ajouter au dépôt. Relancer baseline après en avoir corrigé.\n";
        return kSuccess;
    }

    int listRules() const {
        for (const auto& rule : rules_) {
            const RuleInfo info = rule->info();
            std::cout << info.id << std::string(info.id.size() < 32 ? 32 - info.id.size() : 1, ' ')
                      << toString(info.severity) << '\t' << info.description << '\n';
        }
        return kSuccess;
    }

private:
    std::vector<std::string> programCommand() const {
        if (options_.path.empty()) {
            throw UsageError(options_.command + " attend un programme à exécuter");
        }
        if (!options_.format.empty()) findExporter();  // Une faute de frappe avant l'exécution.
        std::vector<std::string> command{findProfiledProgram()};
        command.insert(command.end(), options_.programArguments.begin(),
                       options_.programArguments.end());
        return command;
    }

    std::string diffCommit(const std::string& path) const {
        const fs::path target = normalized(fromUtf8(path));
        std::error_code error;
        return resolveReference(fs::is_directory(target, error) ? target : target.parent_path(),
                                *options_.diff);
    }

    /// Ne garde que ce qui concerne le diff. Le score reste celui du projet entier.
    void restrictToChanges(Project& project, const std::string& commit) const {
        const Changes changes = readChanges(fromUtf8(project.root), commit);
        const std::size_t hidden = keepChanged(project, changes);
        if (options_.quiet) return;
        std::cerr << "Diff avec " << *options_.diff << " : " << changes.size()
                  << " fichier(s) modifié(s), " << hidden
                  << " problème(s) hors du diff non montré(s) (score : projet entier)\n";
    }

    /// Analyse et présente le projet, complété par une exécution.
    template <typename Writer>
    int finishRun(Project& project, const Writer& writeRun) {
        analyze(project, rules_, makeConfig(fromUtf8(project.root)));
        if (!options_.noBaseline) applyBaseline(project);
        if (!options_.noCache) saveCache(project);
        emit([&](std::ostream& out) {
            if (options_.format.empty()) {
                writeRun(out, options_.output.empty() && isTerminal(kStdout));
            } else {
                findExporter().write(project, out);
            }
        });
        if (options_.format.empty() && !options_.quiet) {
            std::cerr << "Détails : dragon-eyes gui, onglet Profil\n";
        }
        return verdict(project);
    }

    Config makeConfig(const fs::path& path) const {
        Config config;
        std::error_code error;
        const fs::path folder = fs::is_directory(path, error) ? path : path.parent_path();
        const fs::path found = folder / "dragon-eyes.json";
        if (!options_.configFile.empty()) {
            loadConfigFile(fromUtf8(options_.configFile), config);
        } else if (fs::exists(found, error)) {
            loadConfigFile(found, config);
        }
        for (const auto& include : options_.includes) {
            config.includes.push_back(toUtf8(normalized(fromUtf8(include))));
        }
        config.exclude.insert(config.exclude.end(), options_.exclude.begin(),
                              options_.exclude.end());
        config.defines.insert(config.defines.end(), options_.defines.begin(),
                              options_.defines.end());
        if (!options_.standard.empty()) config.standard = options_.standard;
        if (!options_.configuration.empty()) config.configuration = options_.configuration;
        if (!options_.platform.empty()) config.platform = options_.platform;
        if (options_.minSeverity) config.minSeverity = *options_.minSeverity;
        if (options_.jobs) config.jobs = *options_.jobs;
        config.deep |= options_.deep;
        return config;
    }

    Progress progressReporter(const std::string& label) const {
        if (options_.quiet || !isTerminal(kStderr)) return {};
        return [label](std::size_t done, std::size_t total, const std::string& file) {
            std::cerr << "\r\x1b[K" << label << ' ' << done << '/' << total << "  " << file;
            if (done == total) std::cerr << "\r\x1b[K";
            std::cerr.flush();
        };
    }

    Project analyzePath(const std::string& path) {
        const fs::path target = normalized(fromUtf8(path));
        const Config config = makeConfig(target);
        std::string origin;
        std::vector<std::string> notes;
        Project project = readProject(target, config, origin, notes);
        project.commits = readHistory(fromUtf8(project.root), config.maxCommits);
        analyze(project, rules_, config);
        if (!options_.noBaseline) applyBaseline(project);
        if (!options_.quiet) std::cerr << "Source : " << origin << '\n';
        for (const auto& note : notes) std::cerr << "Note : " << note << '\n';
        if (!options_.noCache && !saveCache(project)) {
            std::cerr << "Note : cache non enregistré (dossier en lecture seule ?)\n";
        }
        return project;
    }

    /// Lit les sources C et C++ puis web du chemin, dans un même modèle.
    Project readProject(const fs::path& target, const Config& config, std::string& origin,
                        std::vector<std::string>& notes) const {
        const std::vector<fs::path> web = findWebSources(target, config);
        const std::vector<fs::path> generic = findGenericSources(target, config);
        std::error_code error;
        ProjectSources sources;
        const bool script = !isNativeFile(target) && fs::is_regular_file(target, error) &&
                            (!web.empty() || !generic.empty());
        if (script) {
            sources.root = target.parent_path();
            sources.name = toUtf8(sources.root.filename());
        } else {
            sources = loadProject(target, config);
        }
        const bool native = !sources.units.empty() || !sources.headers.empty();
        if (!native && web.empty() && generic.empty()) {
            throw std::runtime_error("aucun fichier C, C++, JavaScript, TypeScript ou Python trouvé dans " +
                                     toUtf8(target));
        }
        notes = sources.notes;
        origin = native ? sources.origin : "parcours du dossier";
        Project project;
        if (native) {
            project = parseNative(sources, config, notes);
        } else {
            project.name = sources.name;
            project.root = toUtf8(sources.root);
        }
        if (!web.empty()) parseWebSources(web, config, project, notes);
        if (!generic.empty()) parseGenericSources(generic, config, project, notes);
        loadSchema(target, config, project);
        return project;
    }

    Project parseNative(const ProjectSources& sources, const Config& config,
                        std::vector<std::string>& notes) const {
        Project project = parseProject(sources, config, notes, progressReporter("Analyse"));
        if (config.deep) {
            runDeepAnalysis(sources, config, project, notes, progressReporter("Approfondi"));
        }
        if (options_.headerCost) {
            measureHeaders(sources, config, project, notes, progressReporter("En-têtes"));
        }
        return project;
    }

    std::string findProfiledProgram() const {
        const fs::path path = normalized(fromUtf8(options_.path));
        std::error_code error;
        if (fs::is_regular_file(path, error)) return toUtf8(path);
        const fs::path withExtension = fs::path(path) += ".exe";
        if (fs::is_regular_file(withExtension, error)) return toUtf8(withExtension);
        if (const auto found = findProgram(options_.path)) return toUtf8(*found);
        throw std::runtime_error("programme introuvable : " + options_.path);
    }

    /// Sources auxquelles rattacher les mesures. Sans elles, le profil reste utilisable.
    Project profiledProject() {
        if (!options_.project.empty()) return analyzePath(options_.project);
        if (auto cached = loadCache()) return std::move(*cached);
        try {
            return analyzePath(".");
        } catch (const std::runtime_error&) {
            Project empty;
            empty.name = options_.path;
            empty.root = toUtf8(fs::current_path());
            return empty;
        }
    }

    Project resolveProject() {
        if (!options_.path.empty()) return analyzePath(options_.path);
        if (auto cached = loadCache()) return std::move(*cached);
        return analyzePath(".");
    }

    const Exporter& findExporter() const {
        const std::string name = options_.format.empty() ? "json" : options_.format;
        std::string available;
        for (const auto& exporter : exporters_) {
            if (exporter->name() == name) return *exporter;
            available += (available.empty() ? "" : ", ") + exporter->name();
        }
        throw UsageError("format inconnu « " + name + " » (" + available + ")");
    }

    template <typename Writer>
    void emit(const Writer& write) const {
        if (options_.output.empty()) {
            write(std::cout);
            return;
        }
        std::ostringstream buffer;
        write(buffer);
        const fs::path file = fromUtf8(options_.output);
        if (!writeFile(file, buffer.str())) {
            throw std::runtime_error("écriture impossible : " + options_.output);
        }
        std::cerr << "Écrit : " << toUtf8(normalized(file)) << '\n';
    }

    int verdict(const Project& project) const {
        if (!options_.failOn) return kSuccess;
        const bool reached = std::ranges::any_of(project.issues, [&](const Issue& issue) {
            return !issue.known && issue.severity >= *options_.failOn;
        });
        return reached ? kIssuesFound : kSuccess;
    }

    Options options_;
    RuleSet rules_;
    ExporterSet exporters_;
};

int execute(const std::vector<std::string>& arguments) {
    try {
        const Options options = parseOptions(arguments);
        if (options.command.empty() || options.command == "help") {
            std::cout << kHelp;
            return kSuccess;
        }
        if (options.command == "version") {
            std::cout << "dragon-eyes " DRAGON_EYES_VERSION "\n";
            return kSuccess;
        }
        static const std::map<std::string, int (*)(Application&)> commands{
            {"scan", [](Application& app) { return app.scan(); }},
            {"graph", [](Application& app) { return app.graph(); }},
            {"export", [](Application& app) { return app.exportResults(); }},
            {"gui", [](Application& app) { return app.gui(); }},
            {"profile", [](Application& app) { return app.profile(); }},
            {"sanitize", [](Application& app) { return app.sanitize(); }},
            {"baseline", [](Application& app) { return app.baseline(); }},
            {"rules", [](Application& app) { return app.listRules(); }},
        };
        const auto command = commands.find(options.command);
        if (command == commands.end()) {
            throw UsageError("commande inconnue « " + options.command + " »");
        }
        Application application(options);
        return command->second(application);
    } catch (const UsageError& error) {
        std::cerr << "Erreur : " << error.what() << "\nVoir dragon-eyes help.\n";
        return kUsageError;
    } catch (const std::exception& error) {
        std::cerr << "Erreur : " << error.what() << '\n';
        return kFailure;
    }
}

int interactive() {
    std::cout << "Dragon-Eyes " DRAGON_EYES_VERSION " (help pour l'aide, exit pour quitter)\n";
    for (std::string line; std::cout << "> " << std::flush, std::getline(std::cin, line);) {
        const auto arguments = splitCommandLine(line);
        if (arguments.empty()) continue;
        if (arguments.front() == "exit" || arguments.front() == "quit") break;
        execute(arguments);
    }
    return kSuccess;
}

}  // namespace

int runCli(const std::vector<std::string>& arguments) {
    // Hors terminal (CI, script), attendre une saisie n'aurait aucun sens.
    if (arguments.empty() && isTerminal(0)) return interactive();
    return execute(arguments);
}

}  // namespace dragon_eyes
