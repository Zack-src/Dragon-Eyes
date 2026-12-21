#include "report/profile_report.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>

#include "report/serialization.hpp"
#include "util/files.hpp"

using nlohmann::json;

namespace dragon_eyes {

namespace {

std::string bytes(std::uint64_t count) {
    constexpr double kUnit = 1024.0;
    auto value = static_cast<double>(count);
    std::size_t unit = 0;
    constexpr std::array names{"o", "Ko", "Mo", "Go"};
    while (value >= kUnit && unit + 1 < names.size()) {
        value /= kUnit;
        ++unit;
    }
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), unit == 0 ? "%.0f %s" : "%.1f %s", value, names[unit]);
    return text.data();
}

std::string ms(double value) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.1f ms", value);
    return text.data();
}

/// Aligne à droite ; les nombres ne contiennent que de l'ASCII.
std::string column(const std::string& text, std::size_t width) {
    return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}

std::string place(const StackFrame& frame) {
    return frame.file.empty() ? frame.module : frame.file + ":" + std::to_string(frame.line);
}

class TextWriter {
public:
    TextWriter(const Profile& profile, std::ostream& out, bool colors)
        : profile_(profile), out_(out), colors_(colors) {}

    void run() {
        crashes();
        functions();
        allocations();
        threads();
        for (const auto& note : profile_.notes) out_ << "Note : " << note << '\n';
        out_ << "Durée " << ms(profile_.durationMs) << ", processeur " << ms(profile_.cpuMs);
        if (profile_.allocations > 0) {
            out_ << ", " << profile_.allocations << " allocations ("
                 << bytes(profile_.allocatedBytes) << "), pic " << bytes(profile_.peakBytes);
        }
        out_ << ", code de sortie " << profile_.exitCode
             << (profile_.stopped ? " (arrêté par --duration)" : "") << '\n';
    }

private:
    void title(const std::string& text) {
        out_ << (colors_ ? "\x1b[1m" : "") << text << (colors_ ? "\x1b[0m" : "") << '\n';
    }

    void crashes() {
        for (const Crash& crash : profile_.crashes) {
            title("Plantage : " + crash.kind +
                  (crash.detail.empty() ? "" : " (" + crash.detail + ")") + ", fil " +
                  std::to_string(crash.threadId));
            for (const StackFrame& frame : crash.stack) {
                out_ << (frame.functionId.empty() ? "    " : "  > ")
                     << (frame.function.empty() ? "?" : frame.function) << "  " << place(frame)
                     << '\n';
            }
            out_ << '\n';
        }
    }

    void functions() {
        constexpr std::size_t kShown = 20;
        std::size_t shown = 0;
        for (const ProfiledFunction& function : profile_.functions) {
            if (shown == kShown) break;
            if (function.selfMs + function.waitMs + function.totalMs <= 0) continue;
            if (shown++ == 0) {
                title("Temps par fonction (propre, avec appelées, attente)");
            }
            out_ << column(ms(function.selfMs), 12) << column(ms(function.totalMs), 12)
                 << column(ms(function.waitMs), 12) << "  " << function.name << "  "
                 << function.file << ':' << function.line << '\n';
        }
        if (shown > 0) out_ << '\n';
    }

    void allocations() {
        constexpr std::size_t kShown = 10;
        std::size_t shown = 0;
        for (const AllocationSite& site : profile_.allocationSites) {
            if (shown == kShown) break;
            if (shown++ == 0) title("Allocations (nombre, volume, jamais libéré)");
            out_ << column(std::to_string(site.count), 12) << column(bytes(site.bytes), 12)
                 << column(site.liveCount > 0 ? bytes(site.liveBytes) : "-", 12) << "  "
                 << site.stack.front().function << "  " << place(site.stack.front()) << '\n';
        }
        if (shown > 0) out_ << '\n';
    }

    void threads() {
        if (profile_.threads.size() < 2) return;
        title("Fils (processeur, attente, durée de vie)");
        for (const ThreadProfile& thread : profile_.threads) {
            out_ << column(ms(thread.cpuMs), 12) << column(ms(thread.waitMs), 12)
                 << column(ms(thread.endMs - thread.startMs), 12) << "  " << thread.id << ' '
                 << thread.name << '\n';
        }
        out_ << '\n';
    }

    const Profile& profile_;
    std::ostream& out_;
    bool colors_;
};

/// Code des fonctions les plus coûteuses, avec le temps mesuré par ligne.
json hotSources(const Project& project) {
    constexpr std::size_t kMaxFunctions = 15;
    constexpr unsigned kMaxLines = 400;
    const SourceCache sources(fromUtf8(project.root));
    std::map<std::pair<std::string, unsigned>, const ProfileLine*> lines;
    for (const ProfileLine& line : project.profile.lines) lines[{line.file, line.line}] = &line;
    json result = json::array();
    for (const ProfiledFunction& function : project.profile.functions) {
        if (result.size() == kMaxFunctions || function.totalMs <= 0) break;
        if (function.functionId.empty()) continue;
        const std::string& source = sources.get(function.file);
        const auto text = split(source, '\n');
        json code = json::array();
        const unsigned last = std::min(function.endLine, function.line + kMaxLines);
        for (unsigned number = function.line; number <= last && number <= text.size(); ++number) {
            const auto measured = lines.find({function.file, number});
            const bool known = measured != lines.end();
            code.push_back({{"line", number},
                            {"text", std::string(text[number - 1])},
                            {"self", known ? measured->second->selfMs : 0.0},
                            {"total", known ? measured->second->totalMs : 0.0}});
        }
        result.push_back({{"name", function.name},
                          {"file", function.file},
                          {"line", function.line},
                          {"code", std::move(code)}});
    }
    return result;
}

/// Même forme que les autres graphes de l'interface : poids en millisecondes.
json runtimeGraph(const Profile& profile) {
    json nodes = json::array();
    // Une fonction vue seulement par ses allocations n'a ni temps ni relation à montrer.
    std::vector<std::size_t> position;
    position.reserve(profile.functions.size());
    for (const ProfiledFunction& function : profile.functions) {
        position.push_back(nodes.size());
        if (function.totalMs <= 0) continue;
        nodes.push_back({{"id", function.functionId},
                         {"label", function.name},
                         {"kind", "function"},
                         {"file", function.file},
                         {"line", function.line},
                         {"size", function.endLine - function.line + 1},
                         {"complexity", 0},
                         {"errors", 0},
                         {"warnings", 0},
                         {"infos", 0}});
    }
    json edges = json::array();
    for (const ProfileEdge& edge : profile.edges) {
        edges.push_back({{"from", position[edge.from]},
                         {"to", position[edge.to]},
                         {"kind", "call"},
                         {"weight", std::max(1.0, edge.ms)},
                         {"ms", edge.ms}});
    }
    return {{"nodes", std::move(nodes)}, {"edges", std::move(edges)}};
}

}  // namespace

void writeProfile(const Profile& profile, std::ostream& out, bool colors) {
    TextWriter(profile, out, colors).run();
}

json profilePayload(const Project& project) {
    if (project.profile.program.empty()) return nullptr;
    json payload = profileToJson(project.profile);
    payload.erase("lines");
    payload["sources"] = hotSources(project);
    payload["graph"] = runtimeGraph(project.profile);
    return payload;
}

}  // namespace dragon_eyes
