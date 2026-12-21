#include "project/config.hpp"

#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

#include "util/files.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace dragon_eyes {

const RuleSettings* Config::rule(const std::string& id) const {
    const auto it = rules.find(id);
    return it == rules.end() ? nullptr : &it->second;
}

std::optional<Severity> parseSeverity(const std::string& text) {
    if (text == "info") return Severity::Info;
    if (text == "warning") return Severity::Warning;
    if (text == "error") return Severity::Error;
    return std::nullopt;
}

namespace {

Severity requireSeverity(const json& value, const std::string& where) {
    const auto severity = parseSeverity(value.get<std::string>());
    if (!severity) {
        throw std::runtime_error(where + " : sévérité inconnue, attendu info, warning ou error");
    }
    return *severity;
}

RuleSettings parseRule(const std::string& id, const json& value) {
    RuleSettings settings;
    if (value.is_boolean()) {
        settings.enabled = value.get<bool>();
        return settings;
    }
    if (value.is_string()) {
        settings.severity = requireSeverity(value, "rules." + id);
        return settings;
    }
    for (const auto& [key, setting] : value.items()) {
        if (key == "enabled") {
            settings.enabled = setting.get<bool>();
        } else if (key == "severity") {
            settings.severity = requireSeverity(setting, "rules." + id);
        } else {
            settings.numbers[key] = setting.get<double>();
        }
    }
    return settings;
}

LayerRule parseLayer(const json& value) {
    LayerRule layer{value.at("from").get<std::string>(), {}, value.value("reason", std::string{})};
    const json& forbid = value.at("forbid");
    if (forbid.is_string()) {
        layer.forbid.push_back(forbid.get<std::string>());
    } else {
        layer.forbid = forbid.get<std::vector<std::string>>();
    }
    return layer;
}

void apply(const json& document, const fs::path& folder, Config& config) {
    static const std::set<std::string> known{
        "exclude",     "includes", "defines", "standard", "configuration", "platform",
        "minSeverity", "rules",    "jobs",    "deep",     "maxCommits",    "architecture"};
    for (const auto& [key, value] : document.items()) {
        // Une faute de frappe silencieuse laisserait croire que l'option est active.
        if (!known.contains(key)) throw std::runtime_error("clé inconnue « " + key + " »");
    }
    for (const auto& pattern : document.value("exclude", std::vector<std::string>{})) {
        config.exclude.push_back(pattern);
    }
    for (const auto& include : document.value("includes", std::vector<std::string>{})) {
        config.includes.push_back(toUtf8(normalized(folder / fromUtf8(include))));
    }
    for (const auto& define : document.value("defines", std::vector<std::string>{})) {
        config.defines.push_back(define);
    }
    config.standard = document.value("standard", config.standard);
    config.configuration = document.value("configuration", config.configuration);
    config.platform = document.value("platform", config.platform);
    config.jobs = document.value("jobs", config.jobs);
    config.deep = document.value("deep", config.deep);
    config.maxCommits = document.value("maxCommits", config.maxCommits);
    if (document.contains("minSeverity")) {
        config.minSeverity = requireSeverity(document["minSeverity"], "minSeverity");
    }
    for (const auto& layer : document.value("architecture", json::array())) {
        config.layers.push_back(parseLayer(layer));
    }
    if (document.contains("rules")) {
        for (const auto& [id, value] : document["rules"].items()) {
            config.rules[id] = parseRule(id, value);
        }
    }
}

}  // namespace

void loadConfigFile(const fs::path& file, Config& config) {
    const auto text = readFile(file);
    if (!text) throw std::runtime_error("configuration illisible : " + toUtf8(file));
    try {
        apply(json::parse(*text, nullptr, true, true), normalized(file).parent_path(), config);
    } catch (const std::exception& error) {
        throw std::runtime_error("configuration invalide (" + toUtf8(file) + ") : " + error.what());
    }
}

}  // namespace dragon_eyes
