#include "project/msbuild.hpp"

#include <algorithm>
#include <map>
#include <regex>
#include <set>
#include <sstream>

#include "project/packages.hpp"
#include "project/xml.hpp"
#include "util/files.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

constexpr int kMaxImportDepth = 16;

std::string slashes(std::string text) {
    std::ranges::replace(text, '\\', '/');
    return text;
}

std::vector<std::string> splitList(const std::string& text) {
    std::vector<std::string> items;
    std::istringstream stream(text);
    for (std::string item; std::getline(stream, item, ';');) {
        item = trim(item);
        if (!item.empty() && !item.starts_with("%(")) items.push_back(item);
    }
    return items;
}

struct Item {
    std::string include;
    std::map<std::string, std::string> metadata;
};

/// Évaluation partielle : propriétés, conditions simples et imports locaux.
class Evaluator {
public:
    Evaluator(const fs::path& project, const fs::path& solutionDir, const Config& config)
        : project_(project) {
        const auto folder = [](const fs::path& path) { return toUtf8(path) + "/"; };
        set("Configuration", config.configuration);
        set("Platform", config.platform);
        set("ProjectDir", folder(project.parent_path()));
        set("MSBuildProjectDirectory", toUtf8(project.parent_path()));
        set("SolutionDir", folder(solutionDir));
        set("ProjectName", toUtf8(project.stem()));
        set("MSBuildProjectName", toUtf8(project.stem()));
        evaluateFile(project, 0);
    }

    const std::vector<Item>& compiled() const { return compiled_; }
    const std::vector<Item>& headers() const { return headers_; }
    const std::map<std::string, std::string>& defaults() const { return defaults_; }

    std::string property(const std::string& name) const {
        const auto it = properties_.find(lowercase(name));
        return it == properties_.end() ? std::string{} : it->second;
    }

private:
    void set(const std::string& name, std::string value) {
        properties_[lowercase(name)] = std::move(value);
    }

    std::string expand(const std::string& text) const {
        std::string result;
        for (std::size_t i = 0; i < text.size();) {
            if (text.compare(i, 2, "$(") == 0) {
                const auto end = text.find(')', i);
                if (end != std::string::npos) {
                    result += property(text.substr(i + 2, end - i - 2));
                    i = end + 1;
                    continue;
                }
            }
            result += text[i++];
        }
        return result;
    }

    /// Les conditions non reconnues sont supposées vraies.
    bool holds(const xml::Element& element) const {
        const std::string condition = expand(element.attribute("Condition"));
        if (condition.empty()) return true;
        static const std::regex comparison(R"('([^']*)'\s*(==|!=)\s*'([^']*)')");
        static const std::regex disjunction(R"(\bor\b)", std::regex::icase);
        const bool any = std::regex_search(condition, disjunction);
        bool seen = false;
        bool result = !any;
        for (std::sregex_iterator it(condition.begin(), condition.end(), comparison), end;
             it != end; ++it) {
            const bool equal = lowercase((*it)[1]) == lowercase((*it)[3]);
            const bool value = ((*it)[2] == "==") == equal;
            result = any ? (result || value) : (result && value);
            seen = true;
        }
        return !seen || result;
    }

    void evaluateFile(const fs::path& file, int depth) {
        if (depth > kMaxImportDepth || !visited_.insert(toUtf8(file)).second) return;
        const auto text = readFile(file);
        if (!text) return;
        const auto previous = property("MSBuildThisFileDirectory");
        set("MSBuildThisFileDirectory", toUtf8(file.parent_path()) + "/");
        evaluateNodes(xml::parse(*text), file, depth);
        set("MSBuildThisFileDirectory", previous);
    }

    void evaluateNodes(const xml::Element& parent, const fs::path& file, int depth) {
        for (const auto& node : parent.children) {
            if (!holds(node)) continue;
            if (node.name == "ImportGroup") {
                evaluateNodes(node, file, depth);
            } else if (node.name == "Import") {
                evaluateImport(node, file, depth);
            } else {
                for (const auto& entry : node.children) {
                    if (holds(entry)) evaluateEntry(node.name, entry);
                }
            }
        }
    }

    void evaluateImport(const xml::Element& node, const fs::path& file, int depth) {
        const std::string target = slashes(expand(node.attribute("Project")));
        if (target.empty()) return;
        evaluateFile(normalized(file.parent_path() / fromUtf8(target)), depth + 1);
    }

    void evaluateEntry(const std::string& group, const xml::Element& entry) {
        if (group == "PropertyGroup") {
            set(entry.name, trim(expand(entry.text)));
        } else if (group == "ItemGroup") {
            evaluateItem(entry);
        } else if (group == "ItemDefinitionGroup" && entry.name == "ClCompile") {
            mergeMetadata(entry, defaults_);
        }
    }

    void evaluateItem(const xml::Element& entry) {
        if (entry.name != "ClCompile" && entry.name != "ClInclude") return;
        Item item;
        mergeMetadata(entry, item.metadata);
        auto& target = entry.name == "ClCompile" ? compiled_ : headers_;
        for (const auto& include : splitList(expand(entry.attribute("Include")))) {
            for (auto& path : expandWildcard(slashes(include))) {
                item.include = std::move(path);
                target.push_back(item);
            }
        }
    }

    std::vector<std::string> expandWildcard(const std::string& include) const {
        const auto star = include.find('*');
        if (star == std::string::npos) return {include};
        std::vector<std::string> matches;
        const auto slash = include.rfind('/', star);
        const fs::path base = project_.parent_path() /
                              fromUtf8(slash == std::string::npos ? "" : include.substr(0, slash));
        const std::string pattern =
            slash == std::string::npos ? include : include.substr(slash + 1);
        std::error_code error;
        for (fs::recursive_directory_iterator it(base, error), end; !error && it != end;
             it.increment(error)) {
            const std::string relative = toUtf8(it->path().lexically_relative(base));
            if (it->is_regular_file(error) && globMatch(pattern, relative)) {
                matches.push_back(toUtf8(it->path()));
            }
        }
        std::ranges::sort(matches);
        return matches;
    }

    /// « %(Nom) » dans une valeur signifie « ajouter à la valeur héritée ».
    void mergeMetadata(const xml::Element& entry, std::map<std::string, std::string>& into) const {
        for (const auto& metadata : entry.children) {
            if (!holds(metadata)) continue;
            const std::string value = trim(expand(metadata.text));
            auto& slot = into[metadata.name];
            const bool inherits = value.find("%(" + metadata.name + ")") != std::string::npos;
            slot = inherits ? value + ";" + slot : value;
        }
    }

    fs::path project_;
    std::map<std::string, std::string> properties_;
    std::map<std::string, std::string> defaults_;
    std::vector<Item> compiled_;
    std::vector<Item> headers_;
    std::set<std::string> visited_;
};

std::string languageStandard(const std::string& value, bool isC) {
    if (isC) return value.starts_with("stdc") ? "c" + value.substr(4) : "c11";
    if (value == "stdcpplatest") return "c++23";
    if (value.starts_with("stdcpp")) return "c++" + value.substr(6, 2);
    return "c++14";  // Défaut de MSVC.
}

/// Les projets Linux nomment la norme autrement, avec les valeurs de GCC (« gnu++20 »).
std::string linuxStandard(const std::string& value, bool isC) {
    if (value.starts_with("c++") || value.starts_with("gnu++")) return isC ? "" : value;
    const bool c = value.starts_with("c") || value.starts_with("gnu");
    return isC && c ? value : "";
}

std::vector<std::string> compileArguments(const Evaluator& project, const Item& item,
                                          const fs::path& folder, bool isC) {
    const auto metadata = [&](const std::string& name) {
        const auto inherited = project.defaults().find(name);
        const std::string base =
            inherited == project.defaults().end() ? std::string{} : inherited->second;
        const auto own = item.metadata.find(name);
        if (own == item.metadata.end()) return base;
        const bool inherits = own->second.find("%(" + name + ")") != std::string::npos;
        return inherits ? own->second + ";" + base : own->second;
    };

    std::vector<std::string> arguments;
    const std::string standard = metadata(isC ? "LanguageStandard_C" : "LanguageStandard");
    const std::string linux =
        linuxStandard(metadata(isC ? "CLanguageStandard" : "CppLanguageStandard"), isC);
    arguments.push_back("-std=" + (linux.empty() ? languageStandard(standard, isC) : linux));
    for (const auto& define : splitList(metadata("PreprocessorDefinitions"))) {
        arguments.push_back("-D" + define);
    }
    if (project.property("CharacterSet") == "Unicode") {
        arguments.insert(arguments.end(), {"-DUNICODE", "-D_UNICODE"});
    }
    arguments.insert(arguments.end(), {"-D_MT", "-D_DLL"});

    auto includes = splitList(metadata("AdditionalIncludeDirectories"));
    const auto more = splitList(project.property("IncludePath"));
    includes.insert(includes.end(), more.begin(), more.end());
    for (const auto& include : includes) {
        arguments.push_back("-I" + toUtf8(normalized(folder / fromUtf8(slashes(include)))));
    }
    for (const auto& forced : splitList(metadata("ForcedIncludeFiles"))) {
        arguments.insert(arguments.end(), {"-include", slashes(forced)});
    }
    return arguments;
}

}  // namespace

std::vector<fs::path> solutionProjects(const fs::path& solution) {
    std::vector<fs::path> projects;
    const std::string text = readFile(solution).value_or("");
    const auto add = [&](const std::string& relative) {
        if (lowercase(relative).ends_with(".vcxproj")) {
            projects.push_back(normalized(solution.parent_path() / fromUtf8(slashes(relative))));
        }
    };
    if (lowercase(toUtf8(solution.extension())) == ".slnx") {
        const auto visit = [&](const auto& self, const xml::Element& element) -> void {
            if (element.name == "Project") add(element.attribute("Path"));
            for (const auto& child : element.children) self(self, child);
        };
        visit(visit, xml::parse(text));
        return projects;
    }
    static const std::regex entry(R"re(Project\("[^"]*"\)\s*=\s*"[^"]*"\s*,\s*"([^"]+)")re");
    for (std::sregex_iterator it(text.begin(), text.end(), entry), end; it != end; ++it) {
        add((*it)[1]);
    }
    return projects;
}

void loadVcxproj(const fs::path& file, const fs::path& solutionDir, const Config& config,
                 ProjectSources& sources) {
    if (!fs::exists(file)) {
        sources.notes.push_back("Projet introuvable : " + toUtf8(file));
        return;
    }
    const Evaluator project(file, solutionDir, config);
    const fs::path folder = file.parent_path();
    std::vector<std::string> packages;
    for (const auto& found :
         {nugetIncludes(file, solutionDir), vcpkgIncludes(folder, config.platform)}) {
        for (const auto& include : found.folders) {
            packages.insert(packages.end(), {"-isystem", toUtf8(include)});
        }
        sources.notes.insert(sources.notes.end(), found.notes.begin(), found.notes.end());
    }
    for (const auto& item : project.compiled()) {
        const auto excluded = item.metadata.find("ExcludedFromBuild");
        if (excluded != item.metadata.end() && lowercase(excluded->second) == "true") continue;
        const fs::path source = normalized(folder / fromUtf8(item.include));
        if (!fs::exists(source)) {
            sources.notes.push_back("Source introuvable : " + toUtf8(source));
            continue;
        }
        auto arguments = compileArguments(project, item, folder, isCFile(source));
        arguments.insert(arguments.end(), packages.begin(), packages.end());
        sources.units.push_back({source, std::move(arguments)});
    }
    for (const auto& item : project.headers()) {
        const fs::path header = normalized(folder / fromUtf8(item.include));
        if (fs::exists(header)) sources.headers.push_back(header);
    }
}

}  // namespace dragon_eyes
