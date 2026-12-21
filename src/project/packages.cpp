#include "project/packages.hpp"

#include <algorithm>
#include <functional>
#include <optional>

#include "project/xml.hpp"
#include "util/files.hpp"
#include "util/process.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

struct Package {
    std::string id;
    std::string version;  ///< Vide ou flottante : la plus récente installée convient.
};

void visit(const xml::Element& element, const std::function<void(const xml::Element&)>& action) {
    action(element);
    for (const auto& child : element.children) visit(child, action);
}

std::vector<Package> referencedPackages(const fs::path& project) {
    std::vector<Package> packages;
    const auto collect = [&](const fs::path& file, const std::string& tag, const std::string& id) {
        visit(xml::parse(readFile(file).value_or("")), [&](const xml::Element& element) {
            if (element.name != tag || element.attribute(id).empty()) return;
            Package package{element.attribute(id), element.attribute("version")};
            if (package.version.empty()) package.version = element.attribute("Version");
            for (const auto& child : element.children) {
                if (child.name == "Version") package.version = trim(child.text);
            }
            packages.push_back(std::move(package));
        });
    };
    collect(project.parent_path() / "packages.config", "package", "id");
    collect(project, "PackageReference", "Include");
    return packages;
}

/// Dossiers où NuGet dépose les paquets, du plus proche au plus général.
std::vector<fs::path> nugetFolders(const fs::path& project, const fs::path& solutionDir) {
    std::vector<fs::path> folders;
    for (const char* name : {"nuget.config", "NuGet.Config", "NuGet.config"}) {
        visit(xml::parse(readFile(solutionDir / name).value_or("")),
              [&](const xml::Element& element) {
                  if (element.name != "add" || element.attribute("key") != "repositoryPath") return;
                  std::string value = element.attribute("value");
                  std::ranges::replace(value, '\\', '/');
                  folders.push_back(normalized(solutionDir / fromUtf8(value)));
              });
    }
    folders.push_back(solutionDir / "packages");
    folders.push_back(project.parent_path() / "packages");
    if (const auto custom = environmentVariable("NUGET_PACKAGES")) folders.emplace_back(*custom);
#ifdef _WIN32
    const auto home = environmentVariable("USERPROFILE");
#else
    const auto home = environmentVariable("HOME");
#endif
    if (home) folders.push_back(fs::path(*home) / ".nuget" / "packages");
    return folders;
}

std::vector<fs::path> subfolders(const fs::path& folder) {
    std::vector<fs::path> result;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (entry.is_directory(error)) result.push_back(entry.path());
    }
    std::ranges::sort(result);
    return result;
}

/// packages.config range dans « Nom.1.2.3 », PackageReference dans « nom/1.2.3 ».
std::optional<fs::path> locate(const Package& package, const std::vector<fs::path>& folders) {
    std::error_code error;
    for (const fs::path& folder : folders) {
        const fs::path flat = folder / fromUtf8(package.id + "." + package.version);
        if (!package.version.empty() && fs::is_directory(flat, error)) return flat;
        const fs::path nested = folder / fromUtf8(lowercase(package.id));
        if (!package.version.empty() && fs::is_directory(nested / package.version, error)) {
            return nested / package.version;
        }
        const bool floating =
            package.version.empty() || package.version.find('*') != std::string::npos;
        const auto versions = subfolders(nested);
        if (floating && !versions.empty()) return versions.back();
    }
    return std::nullopt;
}

/// Nom de plateforme de Visual Studio ou de CMake vers le début d'un triplet vcpkg.
std::string tripletPrefix(const std::string& platform) {
    const std::string name = lowercase(platform);
    const std::string architecture = name == "win32" ? "x86" : name;
#ifdef _WIN32
    return architecture + "-windows";
#elif defined(__APPLE__)
    return architecture + "-osx";
#else
    return architecture + "-linux";
#endif
}

/// Dossier include/ du triplet dans un dossier « installed ». MSBuild intercale un niveau de plus.
std::optional<fs::path> tripletInclude(const fs::path& installed, const std::string& prefix) {
    std::error_code error;
    for (const fs::path& triplet : subfolders(installed)) {
        const std::string name = toUtf8(triplet.filename());
        if (!name.starts_with(prefix)) continue;
        if (fs::is_directory(triplet / "include", error)) return triplet / "include";
        if (const auto nested = tripletInclude(triplet, prefix)) return nested;
    }
    return std::nullopt;
}

/// Installations globales : VCPKG_ROOT, puis celle déclarée par « vcpkg integrate install ».
std::vector<fs::path> globalRoots() {
    std::vector<fs::path> roots;
    if (const auto root = environmentVariable("VCPKG_ROOT")) roots.emplace_back(*root);
#ifdef _WIN32
    const auto base = environmentVariable("LOCALAPPDATA");
    const fs::path marker = fs::path(base.value_or("")) / "vcpkg" / "vcpkg.path.txt";
#else
    const auto base = environmentVariable("HOME");
    const fs::path marker = fs::path(base.value_or("")) / ".vcpkg" / "vcpkg.path.txt";
#endif
    if (const auto path = readFile(marker); base && path) roots.push_back(fromUtf8(trim(*path)));
    return roots;
}

}  // namespace

PackageIncludes nugetIncludes(const fs::path& project, const fs::path& solutionDir) {
    PackageIncludes result;
    const auto packages = referencedPackages(project);
    if (packages.empty()) return result;
    const auto folders = nugetFolders(project, solutionDir);
    std::error_code error;
    for (const Package& package : packages) {
        const auto location = locate(package, folders);
        if (!location) {
            result.notes.push_back("Paquet NuGet " + package.id + " " + package.version +
                                   " absent : lancer « nuget restore » pour lire ses en-têtes");
            continue;
        }
        for (const char* include : {"build/native/include", "lib/native/include", "include"}) {
            if (fs::is_directory(*location / include, error)) {
                result.folders.push_back(*location / include);
            }
        }
    }
    return result;
}

PackageIncludes vcpkgIncludes(const fs::path& folder, const std::string& platform) {
    const std::string prefix = tripletPrefix(platform);
    std::error_code error;
    for (fs::path current = folder;; current = current.parent_path()) {
        std::vector<fs::path> candidates{current / "vcpkg_installed"};
        for (const fs::path& build : subfolders(current / "build")) {
            candidates.push_back(build / "vcpkg_installed");
        }
        for (const fs::path& candidate : candidates) {
            if (const auto include = tripletInclude(candidate, prefix)) return {{*include}, {}};
        }
        if (fs::exists(current / "vcpkg.json", error)) {
            return {{},
                    {"vcpkg.json sans paquets installés : lancer « vcpkg install » pour lire leurs "
                     "en-têtes"}};
        }
        if (fs::exists(current / ".git", error) || current == current.root_path()) break;
    }
    for (const fs::path& root : globalRoots()) {
        if (const auto include = tripletInclude(root / "installed", prefix))
            return {{*include}, {}};
    }
    return {};
}

}  // namespace dragon_eyes
