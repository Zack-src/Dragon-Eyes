#include "report/baseline.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "util/files.hpp"

using nlohmann::json;

namespace dragon_eyes {

namespace {

constexpr int kVersion = 1;

/// Empreinte du texte d'une ligne, espaces exclus.
class LinePrints {
public:
    explicit LinePrints(const Project& project) : sources_(fromUtf8(project.root)) {}

    std::string of(const Location& location) {
        const auto [file, inserted] = lines_.try_emplace(location.file);
        if (inserted) file->second = split(sources_.get(location.file), '\n');
        const auto& lines = file->second;
        std::uint64_t hash = 0xcbf29ce484222325ULL;  // FNV-1a.
        if (location.line > 0 && location.line <= lines.size()) {
            for (const char c : lines[location.line - 1]) {
                if (c == ' ' || c == '\t' || c == '\r') continue;
                hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
            }
        }
        std::array<char, 17> text{};
        std::snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(hash));
        return text.data();
    }

private:
    SourceCache sources_;
    std::map<std::string, std::vector<std::string_view>> lines_;
};

/// fichier -> règle -> empreintes.
using Known = std::map<std::string, std::map<std::string, std::vector<std::string>>>;

Known readBaseline(const std::filesystem::path& path) {
    const auto text = readFile(path);
    if (!text) return {};
    try {
        const json document = json::parse(*text);
        if (document.at("version") != kVersion) throw std::runtime_error("version inconnue");
        return document.at("issues").get<Known>();
    } catch (const std::exception& error) {
        throw std::runtime_error("référence illisible (" + toUtf8(path) + ") : " + error.what());
    }
}

}  // namespace

std::filesystem::path baselinePath(const Project& project) {
    return fromUtf8(project.root) / "dragon-eyes-baseline.json";
}

bool writeBaseline(const Project& project) {
    LinePrints prints(project);
    Known known;
    for (const Issue& issue : project.issues) {
        known[issue.location.file][issue.ruleId].push_back(prints.of(issue.location));
    }
    const json document = {{"version", kVersion}, {"issues", known}};
    return writeFile(baselinePath(project), document.dump(1) + '\n');
}

void applyBaseline(Project& project) {
    Known known = readBaseline(baselinePath(project));
    LinePrints prints(project);
    for (Issue& issue : project.issues) {
        auto& remaining = known[issue.location.file][issue.ruleId];
        // Chaque entrée ne sert qu'une fois : un second cas identique est bien un nouveau problème.
        const auto match = std::ranges::find(remaining, prints.of(issue.location));
        issue.known = match != remaining.end();
        if (issue.known) remaining.erase(match);
    }
}

}  // namespace dragon_eyes
