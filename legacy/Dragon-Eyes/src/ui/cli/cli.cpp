#include "cli.hpp"

namespace dragon_eyes::cli {

    CLI::CLI(int argc, char** argv)
        : options_("dragon-eyes", "Analyse statique et dynamique de code") {
        setupOptions();
        auto result = options_.parse(argc, argv);

        // Mode interactif si pas de commande
        interactive_ = !result.count("command");
        if (!interactive_) {
            initialCommand_ = result["command"].as<std::string>();
            if (result.count("arguments")) {
                initialArgs_ = result["arguments"].as<std::vector<std::string>>();
            }
        }

        registerCommand("scan",    "Analyse statique du code",        [this](auto&& a){ return handleScan();    });
        registerCommand("analyze", "Exécute les règles d'analyse",    [this](auto&& a){ return handleAnalyze(); });
        registerCommand("graph",   "Génère le graphe de dépendances", [this](auto&& a){ return handleGraph();   });
        registerCommand("export",  "Exporte les résultats",           [this](auto&& a){ return handleExport();  });
        registerCommand("help",    "Affiche l'aide",                  [this](auto&& a){ std::cout << options_.help() << std::endl; return 0; });
        registerCommand("exit",    "Quitte la console",               [this](auto&& a){ return -1; });
    }

    void CLI::registerCommand(const std::string& name, const std::string& description, Handler handler) {
        handlers_[name]     = handler;
        descriptions_[name] = description;
    }

    void CLI::setupOptions() {
        options_.add_options()
            ("c,config",  "Fichier de configuration (YAML/TOML)", cxxopts::value<std::string>())
            ("i,input",   "Chemin du projet à analyser",          cxxopts::value<std::string>())
            ("o,output",  "Répertoire de sortie",                 cxxopts::value<std::string>()->default_value("reports"))
            ("v,verbose", "Mode verbeux",                         cxxopts::value<bool>()->default_value("false"))
            ("command",   "Commande à exécuter",                  cxxopts::value<std::string>())
            ("arguments", "Arguments pour la commande",           cxxopts::value<std::vector<std::string>>());
        options_.parse_positional({"command", "arguments"});
        options_.positional_help("COMMAND [ARGS]");
    }

    int CLI::run() {
        if (interactive_) {
            std::cout << "Dragon-Eyes Console (tapez 'help' pour l'aide)" << std::endl;
            startInteractive();
            return EXIT_SUCCESS;
        } else {
            executeCommand(initialCommand_, initialArgs_);
            return EXIT_SUCCESS;
        }
    }

    void CLI::executeCommand(const std::string& cmd, const std::vector<std::string>& args) {
        auto it = handlers_.find(cmd);
        if (it == handlers_.end()) {
            std::cerr << "Commande inconnue: " << cmd << std::endl;
            return;
        }
        int code = it->second(args);
        if (code < 0) {
            std::cout << "Au revoir!" << std::endl;
            std::exit(EXIT_SUCCESS);
        }
    }

    void CLI::startInteractive() {
        std::string line;
        while (true) {
            std::cout << "> ";
            if (!std::getline(std::cin, line)) break;
            std::istringstream iss(line);
            std::vector<std::string> tokens;
            std::string token;
            while (iss >> token) tokens.push_back(token);
            if (tokens.empty()) continue;
            std::string cmd = tokens[0];
            std::vector<std::string> args(tokens.begin() + 1, tokens.end());
            executeCommand(cmd, args);
        }
    }

    // Points d’extension : implémentez handleScan, handleAnalyze… dans un module séparé
    int handleScan();
    int handleAnalyze();
    int handleGraph();
    int handleExport();

} // namespace dragon_eyes::cli