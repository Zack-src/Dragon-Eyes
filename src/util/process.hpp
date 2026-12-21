// Lancement de processus sans passer par un shell : les noms de fichiers analysés
// ne peuvent donc jamais être interprétés comme des commandes.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dragon_eyes {

struct ProcessResult {
    int exitCode = -1;
    std::string output;  ///< stdout, plus stderr si demandé.
};

/// Retourne nullopt si le programme n'a pas pu être lancé.
std::optional<ProcessResult> runProcess(const std::vector<std::string>& command,
                                        bool captureStderr = false);

struct AttachedResult {
    int exitCode = -1;
    bool stopped = false;  ///< Interrompu au bout du délai.
    std::string errors;    ///< Copie de stderr, montré malgré tout. Vide sous Windows.
};

/// Lance un programme qui garde notre terminal, et attend sa fin. `durationSeconds` nul : sans
/// limite. Retourne nullopt s'il n'a pas pu être lancé.
std::optional<AttachedResult> runAttached(const std::vector<std::string>& command,
                                          unsigned durationSeconds);

#ifdef _WIN32
/// Échappe un argument selon les règles de CommandLineToArgvW.
std::wstring quoteArgument(const std::wstring& argument);
#endif

/// Cherche un exécutable dans le PATH (jamais dans le dossier courant).
std::optional<std::filesystem::path> findProgram(const std::string& name);

/// Variable d'environnement, nullopt si absente ou vide.
std::optional<std::string> environmentVariable(const std::string& name);

/// Transmise aux programmes lancés ensuite. Sans valeur, la variable est supprimée.
void setEnvironmentVariable(const std::string& name, const std::optional<std::string>& value);

/// Ouvre un fichier avec l'application par défaut.
bool openInBrowser(const std::filesystem::path& file);

}  // namespace dragon_eyes
