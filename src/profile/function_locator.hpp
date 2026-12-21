// Retrouve les fonctions du projet d'après les lignes indiquées par les informations de débogage.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "dragon_eyes/model.hpp"

namespace dragon_eyes {

class FunctionLocator {
public:
    explicit FunctionLocator(const Project& project);

    /// Si la trame vient d'une source du projet, complète son fichier (relatif) et sa fonction, et
    /// renvoie vrai. `function`, facultatif, reçoit la fonction trouvée, ou nul.
    bool locate(StackFrame& frame, const FunctionInfo** function = nullptr) const;

private:
    /// Chemin relatif d'une source du projet, ou vide.
    std::string projectFile(const std::string& file) const;
    const FunctionInfo* functionAt(const std::string& file, unsigned line) const;

    std::filesystem::path root_;
    std::map<std::string, std::string> files_;  ///< Chemin en minuscules -> chemin réel.
    std::map<std::string, std::vector<const FunctionInfo*>> functions_;
};

}  // namespace dragon_eyes
