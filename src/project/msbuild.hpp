// Lecture des solutions et projets Visual Studio, sans lancer MSBuild.
#pragma once

#include <filesystem>
#include <vector>

#include "project/config.hpp"
#include "project/loader.hpp"

namespace dragon_eyes {

/// Projets C++ référencés par une solution (.sln ou .slnx).
std::vector<std::filesystem::path> solutionProjects(const std::filesystem::path& solution);

/// Ajoute à `sources` les unités et en-têtes d'un .vcxproj.
void loadVcxproj(const std::filesystem::path& file, const std::filesystem::path& solutionDir,
                 const Config& config, ProjectSources& sources);

}  // namespace dragon_eyes
