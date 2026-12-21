// Conversion du modèle vers et depuis JSON.
#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>

#include "dragon_eyes/model.hpp"
#include "graph/graph.hpp"

namespace dragon_eyes {

/// Version du format JSON, à incrémenter à chaque changement incompatible.
inline constexpr int kSchemaVersion = 5;

nlohmann::json projectToJson(const Project& project);
/// Lève une exception si le document est invalide ou d'une autre version.
Project projectFromJson(const nlohmann::json& document);
nlohmann::json profileToJson(const Profile& profile);
nlohmann::json sanitizerToJson(const SanitizerRun& run);
nlohmann::json headerCostsToJson(const Project& project);
nlohmann::json graphToJson(const Graph& graph);

/// Résultat du dernier `scan`, réutilisé par `graph` et `export` sans chemin.
std::filesystem::path cachePath();
bool saveCache(const Project& project);
std::optional<Project> loadCache();

const char* toString(Severity severity);
const char* toString(Category category);
const char* toString(EdgeKind kind);
const char* toString(NodeKind kind);

}  // namespace dragon_eyes
