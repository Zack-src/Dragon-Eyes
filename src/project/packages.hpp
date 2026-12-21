// En-têtes fournis par NuGet et vcpkg, cherchés parmi les paquets déjà installés.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace dragon_eyes {

struct PackageIncludes {
    std::vector<std::filesystem::path> folders;
    std::vector<std::string> notes;  ///< Paquets demandés mais absents.
};

/// Paquets référencés par un .vcxproj (packages.config ou PackageReference).
PackageIncludes nugetIncludes(const std::filesystem::path& project,
                              const std::filesystem::path& solutionDir);

/// `platform` : x64, Win32, ARM64... Cherche vcpkg.json depuis `folder` jusqu'à la racine du dépôt
/// Git et, à défaut, une installation globale de vcpkg.
PackageIncludes vcpkgIncludes(const std::filesystem::path& folder, const std::string& platform);

}  // namespace dragon_eyes
