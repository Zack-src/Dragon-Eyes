// Accès fichiers et chemins. Tous les chemins `std::string` sont en UTF-8 avec '/'.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dragon_eyes {

std::filesystem::path fromUtf8(std::string_view text);
std::string toUtf8(const std::filesystem::path& path);

std::optional<std::string> readFile(const std::filesystem::path& path);
bool writeFile(const std::filesystem::path& path, std::string_view content);

/// Chemin absolu normalisé, sans exiger que le fichier existe.
std::filesystem::path normalized(const std::filesystem::path& path);

/// Chemin relatif à `root`, ou vide si `path` est en dehors.
std::string relativeTo(const std::filesystem::path& root, const std::filesystem::path& path);

/// Motif simple : '*' (hors '/'), '**' (tout), '?'. Insensible à la casse sous Windows.
bool globMatch(std::string_view pattern, std::string_view text);

/// Vrai si un motif correspond au chemin entier ou à l'un de ses segments.
bool isExcluded(const std::vector<std::string>& patterns, const std::string& relativePath);

bool isSourceFile(const std::filesystem::path& path);
bool isHeaderFile(const std::filesystem::path& path);
bool isCFile(const std::filesystem::path& path);
/// C ou C++, source ou en-tête.
bool isNativeFile(const std::filesystem::path& path);
/// JavaScript, TypeScript ou JSX.
bool isWebFile(const std::filesystem::path& path);

std::string lowercase(std::string text);
std::string trim(std::string_view text);
/// Morceaux entre séparateurs, y compris vides. Vues sur `text`.
std::vector<std::string_view> split(std::string_view text, char separator);

std::filesystem::path executableDirectory();

/// Cache de contenus, indexé par chemin relatif à la racine.
class SourceCache {
public:
    explicit SourceCache(std::filesystem::path root) : root_(std::move(root)) {}
    const std::string& get(const std::string& relativePath) const;

private:
    std::filesystem::path root_;
    mutable std::unordered_map<std::string, std::string> contents_;
};

}  // namespace dragon_eyes
