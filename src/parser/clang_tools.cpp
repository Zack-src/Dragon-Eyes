// Analyses qui lancent l'exécutable clang : exécution symbolique et coût des en-têtes.
#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <tuple>

#include "parser/parser.hpp"
#include "util/files.hpp"
#include "util/parallel.hpp"
#include "util/process.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace dragon_eyes {

namespace {

/// De préférence le clang de même version que libclang, sinon celui du PATH.
std::optional<fs::path> findClang() {
#ifdef DRAGON_EYES_CLANG_EXECUTABLE
    std::error_code error;
    const fs::path configured = fromUtf8(DRAGON_EYES_CLANG_EXECUTABLE);
    if (fs::exists(configured, error)) return configured;
#endif
    return findProgram("clang");
}

struct HeaderTime {
    double total = 0.0;
    double self = 0.0;
};

struct SourceEvent {
    std::string file;
    double start = 0.0;
    double duration = 0.0;
};

/// Évènements « Source » d'une trace -ftime-trace : un par fichier lu.
std::vector<SourceEvent> sourceEvents(const json& trace) {
    std::vector<SourceEvent> events;
    for (const auto& event : trace.value("traceEvents", json::array())) {
        if (event.value("name", "") != "Source") continue;
        const double time = event.value("ts", 0.0);
        // Depuis LLVM 20, la durée est donnée par une paire début (b) et fin (e) consécutive.
        if (event.value("ph", "") == "e") {
            if (!events.empty()) events.back().duration = time - events.back().start;
        } else if (event.contains("args")) {
            events.push_back({event["args"].value("detail", ""), time, event.value("dur", 0.0)});
        }
    }
    return events;
}

/// Temps par en-tête d'une unité. L'imbrication des évènements reflète celle des inclusions.
std::map<std::string, HeaderTime> readTrace(const std::string& text) {
    const json trace = json::parse(text, nullptr, false);
    if (!trace.is_object()) return {};
    std::vector<SourceEvent> events = sourceEvents(trace);
    std::ranges::sort(events, [](const SourceEvent& a, const SourceEvent& b) {
        return std::tuple(a.start, -a.duration) < std::tuple(b.start, -b.duration);
    });
    constexpr double kMicroseconds = 1000.0;
    std::map<std::string, HeaderTime> times;
    std::vector<const SourceEvent*> open;
    for (const SourceEvent& event : events) {
        while (!open.empty() && open.back()->start + open.back()->duration <= event.start) {
            open.pop_back();
        }
        HeaderTime& time = times[event.file];
        time.total += event.duration / kMicroseconds;
        time.self += event.duration / kMicroseconds;
        if (!open.empty()) times[open.back()->file].self -= event.duration / kMicroseconds;
        open.push_back(&event);
    }
    return times;
}

/// Noms sous lesquels présenter les en-têtes inclus directement par le projet.
class HeaderNames {
public:
    HeaderNames(const ProjectSources& sources, const Project& project) : root_(sources.root) {
        for (const auto& file : project.files) {
            for (const auto& include : file.includes) {
                if (include.target.empty()) external_.insert(include.spelling);
            }
        }
    }

    /// Vide pour un en-tête interne à une bibliothèque, que l'utilisateur n'a pas choisi.
    std::string nameOf(const std::string& path) const {
        const fs::path file = normalized(fromUtf8(path));
        const std::string relative = relativeTo(root_, file);
        if (!relative.empty() && !isExcluded({"third_party", "external", "vendor"}, relative)) {
            return relative;
        }
        const std::string full = toUtf8(file);
        for (std::size_t slash = full.rfind('/'); slash != std::string::npos && slash > 0;
             slash = full.rfind('/', slash - 1)) {
            std::string spelling = full.substr(slash + 1);
            if (external_.contains(spelling)) return spelling;
        }
        return {};
    }

    bool isExternal(const std::string& name) const { return external_.contains(name); }

private:
    fs::path root_;
    std::set<std::string> external_;
};

/// Dossier supprimé en fin de portée.
class TemporaryFolder {
public:
    TemporaryFolder() {
        const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() / ("dragon-eyes-" + std::to_string(unique));
        fs::create_directories(path_);
    }
    ~TemporaryFolder() {
        std::error_code error;
        fs::remove_all(path_, error);
    }
    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

}  // namespace

void runDeepAnalysis(const ProjectSources& sources, const Config& config, Project& project,
                     std::vector<std::string>& notes, const Progress& progress) {
    const auto clang = findClang();
    if (!clang) {
        notes.emplace_back("Analyse approfondie ignorée : clang introuvable dans le PATH");
        return;
    }
    static const std::regex line(R"(^(.+):(\d+):(\d+): warning: (.*) \[([\w.]+)\]\r?$)");
    std::mutex resultMutex;
    std::size_t done = 0;
    std::size_t failures = 0;
    std::set<std::tuple<std::string, unsigned, unsigned, std::string>> seen;
    parallelFor(sources.units.size(), config.jobs, [&](std::size_t index) {
        const auto& unit = sources.units[index];
        std::vector<std::string> command{
            toUtf8(*clang), "--analyze", "--analyzer-output",
            "text",         "-w",        "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"};
        command.insert(command.end(), unit.arguments.begin(), unit.arguments.end());
        command.push_back(toUtf8(unit.file));
        const auto result = runProcess(command, true);

        const std::lock_guard lock(resultMutex);
        if (!result || result->exitCode != 0) ++failures;
        std::istringstream output(result ? result->output : "");
        for (std::string text; std::getline(output, text);) {
            std::smatch match;
            if (!std::regex_match(text, match, line)) continue;
            const std::string file = relativeTo(sources.root, normalized(fromUtf8(match[1].str())));
            if (file.empty() || isExcluded(config.exclude, file)) continue;
            const auto number = static_cast<unsigned>(std::stoul(match[2]));
            const auto column = static_cast<unsigned>(std::stoul(match[3]));
            if (seen.emplace(file, number, column, match[5]).second) {
                project.diagnostics.push_back({match[5], {file, number, column}, match[4], false});
            }
        }
        if (progress) progress(++done, sources.units.size(), toUtf8(unit.file.filename()));
    });
    if (failures > 0) {
        notes.push_back("Analyse approfondie : échec de clang sur " + std::to_string(failures) +
                        " unité(s)");
    }
}

void measureHeaders(const ProjectSources& sources, const Config& config, Project& project,
                    std::vector<std::string>& notes, const Progress& progress) {
    const auto clang = findClang();
    if (!clang) {
        notes.emplace_back("Coût des en-têtes non mesuré : clang introuvable dans le PATH");
        return;
    }
    const HeaderNames names(sources, project);
    const TemporaryFolder folder;
    std::map<std::string, HeaderCost> costs;
    std::mutex resultMutex;
    std::size_t done = 0;
    std::size_t failures = 0;
    parallelFor(sources.units.size(), config.jobs, [&](std::size_t index) {
        const auto& unit = sources.units[index];
        const fs::path trace = folder.path() / (std::to_string(index) + ".json");
        std::vector<std::string> command{toUtf8(*clang), "-fsyntax-only", "-w",
                                         "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"};
        command.insert(command.end(), unit.arguments.begin(), unit.arguments.end());
        command.insert(command.end(),
                       {"-Xclang", "-ftime-trace=" + toUtf8(trace), toUtf8(unit.file)});
        runProcess(command);
        const auto times = readTrace(readFile(trace).value_or(""));

        const std::lock_guard lock(resultMutex);
        if (times.empty()) ++failures;
        for (const auto& [path, time] : times) {
            const std::string name = names.nameOf(path);
            if (name.empty()) continue;
            HeaderCost& cost = costs[name];
            cost.inProject = !names.isExternal(name);
            ++cost.units;
            cost.totalMs += time.total;
            cost.selfMs += std::max(0.0, time.self);
        }
        if (progress) progress(++done, sources.units.size(), toUtf8(unit.file.filename()));
    });
    if (failures > 0 && failures == sources.units.size()) {
        notes.emplace_back("Coût des en-têtes non mesuré : clang n'a produit aucune trace");
    }
    for (auto& [name, cost] : costs) {
        cost.name = name;
        project.headerCosts.push_back(std::move(cost));
    }
    std::ranges::sort(project.headerCosts, std::greater{}, &HeaderCost::totalMs);
}

}  // namespace dragon_eyes
