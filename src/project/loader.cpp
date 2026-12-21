#include "project/loader.hpp"

#include <algorithm>
#include <map>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>
#include <stdexcept>

#include "project/msbuild.hpp"
#include "project/packages.hpp"
#include "util/files.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace dragon_eyes {

namespace {

class CommandLineSplitter {
public:
    explicit CommandLineSplitter(const std::string& line) : line_(line) {}

    std::vector<std::string> run() {
        for (; position_ < line_.size(); ++position_) {
            if (isEscape()) {
                add(line_[++position_]);
            } else if (quote_ != '\0') {
                quoted(line_[position_]);
            } else {
                unquoted(line_[position_]);
            }
        }
        finishArgument();
        return std::move(arguments_);
    }

private:
    /// '\' n'échappe que les guillemets et lui-même : sinon c'est un chemin Windows.
    bool isEscape() const {
        if (line_[position_] != '\\' || quote_ == '\'' || position_ + 1 >= line_.size()) {
            return false;
        }
        const char next = line_[position_ + 1];
        return next == '"' || (next == '\\' && quote_ == '"');
    }

    void quoted(char c) {
        if (c == quote_) {
            quote_ = '\0';
        } else {
            add(c);
        }
    }

    void unquoted(char c) {
        constexpr std::string_view spaces = " \t\r\n";
        if (c == '"' || c == '\'') {
            quote_ = c;
            started_ = true;  // "" est un argument vide, mais bien présent.
        } else if (spaces.find(c) != std::string_view::npos) {
            finishArgument();
        } else {
            add(c);
        }
    }

    void add(char c) {
        current_ += c;
        started_ = true;
    }

    void finishArgument() {
        if (started_) arguments_.push_back(std::move(current_));
        current_.clear();
        started_ = false;
    }

    const std::string& line_;
    std::size_t position_ = 0;
    char quote_ = '\0';
    bool started_ = false;
    std::string current_;
    std::vector<std::string> arguments_;
};

/// Option acceptée, et sa traduction pour clang.
struct AcceptedOption {
    std::string_view prefix;
    std::string_view output;
    bool separate = false;  ///< Valeur dans un argument distinct.
    bool isPath = false;
};

/// Liste blanche : -fplugin, -Xclang -load, etc. feraient exécuter du code par libclang.
/// Le premier préfixe qui correspond l'emporte.
constexpr AcceptedOption kAcceptedOptions[] = {
    {"-std:", "-std="},
    {"-std=", "-std="},
    {"/std:", "-std="},
    {"-external:I", "-isystem", true, true},
    {"/external:I", "-isystem", true, true},
    {"-isystem", "-isystem", true, true},
    {"-iquote", "-iquote", true, true},
    {"-include", "-include", true},
    {"-FI", "-include", true},
    {"/FI", "-include", true},
    {"-I", "-I", false, true},
    {"/I", "-I", false, true},
    {"-D", "-D"},
    {"/D", "-D"},
    {"-U", "-U"},
    {"/U", "-U"},
};

const AcceptedOption* findOption(const std::string& argument) {
    const auto option = std::ranges::find_if(
        kAcceptedOptions, [&](const AcceptedOption& o) { return argument.starts_with(o.prefix); });
    return option == std::end(kAcceptedOptions) ? nullptr : &*option;
}

bool isSafeFlag(const std::string& argument) {
    static const std::set<std::string> flags{
        "-pthread", "-fno-exceptions", "-fno-rtti",    "-fexceptions", "-frtti", "-m32",
        "-m64",     "-fms-extensions", "-fpermissive", "-ansi"};
    return flags.contains(argument);
}

}  // namespace

std::vector<std::string> splitCommandLine(const std::string& line) {
    return CommandLineSplitter(line).run();
}

std::vector<std::string> sanitizeArguments(const std::vector<std::string>& command,
                                           const fs::path& directory) {
    // Ailleurs que chez MSVC, « /Users/... » est un chemin et non l'option /U.
    const std::string compiler = command.empty() ? "" : lowercase(command.front());
    const bool slashOptions = compiler.ends_with("cl.exe") || compiler.ends_with("cl");
    std::vector<std::string> result;
    for (std::size_t i = 1; i < command.size(); ++i) {
        const std::string& argument = command[i];
        if (argument.starts_with('/') && !slashOptions) continue;
        if (isSafeFlag(argument)) result.push_back(argument);
        const AcceptedOption* option = findOption(argument);
        if (option == nullptr) continue;
        std::string value = argument.substr(option->prefix.size());
        if (value.empty() && i + 1 < command.size()) value = command[++i];
        if (value == "c++latest") value = "c++23";
        if (option->isPath) value = toUtf8(normalized(directory / fromUtf8(value)));
        if (option->separate) {
            result.emplace_back(option->output);
            result.push_back(std::move(value));
        } else {
            result.push_back(std::string(option->output) + value);
        }
    }
    return result;
}

namespace {

struct Listing {
    std::vector<fs::path> sources;
    std::vector<fs::path> headers;
};

Listing listFiles(const fs::path& root, const Config& config) {
    Listing listing;
    std::error_code error;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error);
    for (const fs::recursive_directory_iterator end; !error && it != end; it.increment(error)) {
        const fs::path& path = it->path();
        std::error_code ignored;
        if (isExcluded(config.exclude, toUtf8(path.lexically_relative(root)))) {
            if (it->is_directory(ignored)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ignored)) continue;
        if (isSourceFile(path)) listing.sources.push_back(path);
        if (isHeaderFile(path)) listing.headers.push_back(path);
    }
    std::ranges::sort(listing.sources);
    std::ranges::sort(listing.headers);
    return listing;
}

/// Sans système de build exploitable : chaque dossier contenant des en-têtes, et son
/// parent (pour `#include "module/fichier.h"`), devient un chemin d'inclusion.
std::vector<std::string> guessIncludes(const fs::path& root, const Listing& listing) {
    constexpr std::size_t kMaxIncludes = 256;
    std::vector<std::string> arguments{"-I" + toUtf8(root)};
    std::set<fs::path> folders;
    for (const auto& header : listing.headers) {
        folders.insert(header.parent_path());
        if (header.parent_path() != root) folders.insert(header.parent_path().parent_path());
    }
    for (const auto& folder : folders) {
        if (arguments.size() >= kMaxIncludes) break;
        arguments.push_back("-I" + toUtf8(folder));
    }
    // Les bibliothèques embarquées ne sont pas analysées, mais restent à inclure.
    for (const char* name : {"third_party", "thirdparty", "3rdparty", "external", "vendor"}) {
        std::error_code error;
        if (!fs::is_directory(root / name, error)) continue;
        const std::string base = toUtf8(root / name);
        arguments.insert(arguments.end(), {"-isystem", base});
        for (const auto& library : fs::directory_iterator(root / name, error)) {
            const fs::path include = library.path() / "include";
            if (fs::is_directory(include, error)) {
                arguments.insert(arguments.end(), {"-isystem", toUtf8(include)});
            }
        }
    }
    return arguments;
}

void loadCompileCommands(const fs::path& file, ProjectSources& sources) {
    const auto database = json::parse(readFile(file).value_or(""), nullptr, false);
    if (!database.is_array()) {
        throw std::runtime_error("base de compilation invalide : " + toUtf8(file));
    }
    std::set<fs::path> seen;
    for (const auto& entry : database) {
        if (!entry.is_object() || !entry.contains("file")) continue;
        const fs::path directory =
            file.parent_path() / fromUtf8(entry.value("directory", std::string{}));
        const fs::path source = normalized(directory / fromUtf8(entry["file"].get<std::string>()));
        std::error_code error;
        const bool usable = isSourceFile(source) && fs::exists(source, error);
        if (!usable || !seen.insert(source).second) continue;
        const auto command = entry.contains("arguments")
                                 ? entry["arguments"].get<std::vector<std::string>>()
                                 : splitCommandLine(entry.value("command", std::string{}));
        sources.units.push_back({source, sanitizeArguments(command, directory)});
    }
}

using Variables = std::map<std::string, std::string>;

/// Remplace $(NOM) et ${NOM}, y compris quand leur valeur en contient d'autres.
std::string expandVariables(std::string text, const Variables& variables) {
    static const std::regex reference(R"(\$[({](\w+)[)}])");
    constexpr int kMaxPasses = 5;
    constexpr std::size_t kMaxLength = 1U << 20U;  // Références circulaires.
    for (int pass = 0; pass < kMaxPasses; ++pass) {
        std::string expanded;
        auto position = text.cbegin();
        for (std::sregex_iterator it(text.begin(), text.end(), reference), end; it != end; ++it) {
            expanded.append(position, (*it)[0].first);
            const auto variable = variables.find((*it)[1]);
            if (variable != variables.end()) expanded += variable->second;
            position = (*it)[0].second;
        }
        expanded.append(position, text.cend());
        if (expanded == text || expanded.size() > kMaxLength) break;
        text = std::move(expanded);
    }
    return text;
}

/// Tout le texte du Makefile, variables remplacées par leur valeur.
std::string makefileText(const fs::path& makefile) {
    static const std::regex continuation(R"(\\\r?\n)");
    static const std::regex assignment(R"(^\s*([A-Za-z_]\w*)\s*(\+|:|\?)?=\s*(.*?)\s*$)");
    const std::string source =
        std::regex_replace(readFile(makefile).value_or(""), continuation, " ");
    Variables variables;
    std::string text;
    for (const auto raw : split(source, '\n')) {
        const std::string line(raw.substr(0, raw.find('#')));
        std::smatch match;
        if (!std::regex_match(line, match, assignment)) {
            text += " " + line;
            continue;
        }
        auto& variable = variables[match[1]];
        variable = match[2] == "+" ? variable + " " + match[3].str() : match[3].str();
    }
    for (const auto& [name, value] : variables) text += " " + value;
    return expandVariables(std::move(text), variables);
}

/// Lecture textuelle : on ne retient que les options -I, -D et -std.
std::vector<std::string> makefileArguments(const fs::path& makefile) {
    const auto isRelevant = [](const std::string& argument) {
        const bool known = argument.starts_with("-I") || argument.starts_with("-D") ||
                           argument.starts_with("-std=");
        return known && argument.size() > 2 && argument.find('$') == std::string::npos;
    };
    std::vector<std::string> command{"cc"};
    std::set<std::string> seen;
    for (auto& argument : splitCommandLine(makefileText(makefile))) {
        if (isRelevant(argument) && seen.insert(argument).second) {
            command.push_back(std::move(argument));
        }
    }
    return sanitizeArguments(command, makefile.parent_path());
}

std::vector<fs::path> entriesWithExtension(const fs::path& folder, const std::string& extension) {
    std::vector<fs::path> matches;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (lowercase(toUtf8(entry.path().extension())) == extension) {
            matches.push_back(entry.path());
        }
    }
    std::ranges::sort(matches);
    return matches;
}

/// Fichier de build à utiliser pour un dossier, du plus fiable au moins fiable.
fs::path findBuildFile(const fs::path& folder) {
    std::error_code error;
    const std::string database = "compile_commands.json";
    if (fs::exists(folder / database, error)) return folder / database;
    fs::path newest;
    fs::file_time_type newestTime;
    for (const fs::path& parent : {folder, folder / "build", folder / "out" / "build"}) {
        for (const auto& entry : fs::directory_iterator(parent, error)) {
            const fs::path candidate = entry.path() / database;
            const auto time = fs::last_write_time(candidate, error);
            if (!error && (newest.empty() || time > newestTime)) {
                newest = candidate;
                newestTime = time;
            }
        }
    }
    if (!newest.empty()) return newest;
    for (const char* extension : {".sln", ".slnx", ".vcxproj"}) {
        const auto matches = entriesWithExtension(folder, extension);
        if (!matches.empty()) return matches.front();
    }
    for (const char* name : {"GNUmakefile", "makefile", "Makefile"}) {
        if (fs::is_regular_file(folder / name, error)) return folder / name;
    }
    return {};
}

/// Pour un sous-dossier (`scan ./src/`), le build est décrit plus haut : on remonte au plus
/// jusqu'à la racine du dépôt Git.
fs::path findParentBuildFile(fs::path folder) {
    std::error_code error;
    while (!fs::exists(folder / ".git", error) && folder != folder.root_path()) {
        folder = folder.parent_path();
        fs::path build = findBuildFile(folder);
        if (!build.empty()) return build;
    }
    return {};
}

/// Dossier commun au fichier de build et à toutes les sources.
fs::path commonRoot(fs::path root, const std::vector<TranslationUnit>& units) {
    for (const auto& unit : units) {
        while (relativeTo(root, unit.file).empty() && root != root.root_path()) {
            root = root.parent_path();
        }
    }
    return root;
}

void addDirectoryUnits(const Listing& listing, std::vector<std::string> arguments,
                       const Config& config, ProjectSources& sources) {
    const auto packages = vcpkgIncludes(sources.root, config.platform);
    for (const auto& include : packages.folders) {
        arguments.insert(arguments.end(), {"-isystem", toUtf8(include)});
    }
    sources.notes.insert(sources.notes.end(), packages.notes.begin(), packages.notes.end());
    for (const auto& source : listing.sources) sources.units.push_back({source, arguments});
}

void loadBuildFile(const fs::path& build, const Config& config, ProjectSources& sources) {
    const std::string name = toUtf8(build.filename());
    const std::string extension = lowercase(toUtf8(build.extension()));
    if (name == "compile_commands.json") {
        sources.origin = "base de compilation " + name;
        loadCompileCommands(build, sources);
    } else if (extension == ".sln" || extension == ".slnx") {
        sources.origin = "solution " + name;
        sources.name = toUtf8(build.stem());
        for (const auto& project : solutionProjects(build)) {
            loadVcxproj(project, build.parent_path(), config, sources);
        }
    } else if (extension == ".vcxproj") {
        sources.origin = "projet " + name;
        sources.name = toUtf8(build.stem());
        loadVcxproj(build, build.parent_path(), config, sources);
    } else {
        sources.origin = name;
        const Listing listing = listFiles(build.parent_path(), config);
        auto arguments = makefileArguments(build);
        const auto guessed = guessIncludes(build.parent_path(), listing);
        arguments.insert(arguments.end(), guessed.begin(), guessed.end());
        addDirectoryUnits(listing, std::move(arguments), config, sources);
    }
}

void applyConfig(const Config& config, ProjectSources& sources) {
    for (auto& unit : sources.units) {
        auto& arguments = unit.arguments;
        const bool isC = isCFile(unit.file);
        const bool compatible = config.standard.starts_with("c++") != isC;
        if (!config.standard.empty() && compatible) {
            std::erase_if(arguments, [](const auto& a) { return a.starts_with("-std="); });
            arguments.push_back("-std=" + config.standard);
        }
        const bool hasStandard =
            std::ranges::any_of(arguments, [](const auto& a) { return a.starts_with("-std="); });
        if (!hasStandard && !isC) arguments.emplace_back("-std=c++20");
        if (isC) {
            std::erase_if(arguments, [](const auto& a) {
                return a.starts_with("-std=c++") || a.starts_with("-std=gnu++");
            });
        }
        for (const auto& include : config.includes) arguments.push_back("-I" + include);
        for (const auto& define : config.defines) arguments.push_back("-D" + define);
    }
}

ProjectSources loadSingleFile(const fs::path& file, const Config& config) {
    ProjectSources sources;
    sources.root = file.parent_path();
    sources.name = toUtf8(sources.root.filename());
    sources.origin = "fichier isolé";
    if (isSourceFile(file)) {
        sources.units.push_back({file, {"-I" + toUtf8(sources.root)}});
    } else {
        sources.headers.push_back(file);
    }
    applyConfig(config, sources);
    return sources;
}

/// Unités décrites par le build du dossier ou, à défaut, d'un de ses parents.
void loadFolderUnits(const fs::path& folder, const Config& config, ProjectSources& sources) {
    if (const fs::path build = findBuildFile(folder); !build.empty()) {
        loadBuildFile(build, config, sources);
        return;
    }
    const fs::path inherited = findParentBuildFile(folder);
    if (inherited.empty()) return;
    const std::string name = sources.name;
    loadBuildFile(inherited, config, sources);
    sources.name = name;
    std::erase_if(sources.units,
                  [&](const auto& unit) { return relativeTo(folder, unit.file).empty(); });
    // Ce build concerne autre chose : ses limites n'intéressent pas l'utilisateur.
    if (sources.units.empty()) sources = {name, {}, folder, {}, {}, {}};
}

}  // namespace

ProjectSources loadProject(const fs::path& path, const Config& config) {
    std::error_code error;
    if (!fs::exists(path, error)) throw std::runtime_error("chemin introuvable : " + toUtf8(path));
    const fs::path target = normalized(path);
    const bool isFolder = fs::is_directory(target, error);
    if (!isFolder && (isSourceFile(target) || isHeaderFile(target))) {
        return loadSingleFile(target, config);
    }

    ProjectSources sources;
    sources.root = isFolder ? target : target.parent_path();
    sources.name = toUtf8(sources.root.filename());
    if (isFolder) {
        loadFolderUnits(target, config, sources);
    } else {
        loadBuildFile(target, config, sources);
        sources.root = commonRoot(sources.root, sources.units);
    }

    const auto outside = [&](const fs::path& file) {
        const std::string relative = relativeTo(sources.root, file);
        return relative.empty() || isExcluded(config.exclude, relative);
    };
    std::erase_if(sources.units, [&](const auto& unit) { return outside(unit.file); });
    const Listing listing = listFiles(sources.root, config);
    if (sources.units.empty()) {
        if (!sources.origin.empty()) {
            sources.notes.push_back("Aucune source décrite (" + sources.origin +
                                    ") : parcours du dossier");
        }
        sources.origin = "parcours du dossier";
        addDirectoryUnits(listing, guessIncludes(sources.root, listing), config, sources);
    }
    sources.headers.insert(sources.headers.end(), listing.headers.begin(), listing.headers.end());
    std::erase_if(sources.headers, outside);
    std::ranges::sort(sources.headers);
    const auto duplicates = std::ranges::unique(sources.headers);
    sources.headers.erase(duplicates.begin(), duplicates.end());
    applyConfig(config, sources);
    return sources;
}

}  // namespace dragon_eyes
