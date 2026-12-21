#ifndef CLI_HPP
#define CLI_HPP

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <cxxopts.hpp>

namespace dragon_eyes::cli {

    using Handler = std::function<int(const std::vector<std::string>&)>;

    class CLI {
    public:
        CLI(int argc, char** argv);
        int run();

        // Enregistrement dynamique de commandes
        void registerCommand(const std::string& name,
            const std::string& description,
            Handler handler);

    private:
        void setupOptions();
        void parseArgs();
        void executeCommand(const std::string& cmd,
            const std::vector<std::string>& args);
        void startInteractive();

        // Handlers et descriptions
        std::unordered_map<std::string, Handler> handlers_;
        std::unordered_map<std::string, std::string> descriptions_;

        // Options CLI
        cxxopts::Options options_;
        std::string initialCommand_;
        std::vector<std::string> initialArgs_;
        bool interactive_ = false;
    };

} // namespace dragon_eyes::cli

#endif