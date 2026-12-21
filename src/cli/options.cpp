#include "cli/options.hpp"

#include <charconv>
#include <filesystem>
#include <functional>
#include <map>

#include "project/config.hpp"
#include "util/files.hpp"

namespace dragon_eyes {

namespace {

Severity severityValue(const std::string& text) {
    const auto severity = parseSeverity(text);
    if (!severity) throw UsageError("sévérité inconnue « " + text + " » (info, warning, error)");
    return *severity;
}

unsigned numberValue(const std::string& text) {
    unsigned value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw UsageError("nombre attendu, reçu « " + text + " »");
    }
    return value;
}

GraphLevel levelValue(const std::string& text) {
    if (text == "file") return GraphLevel::File;
    if (text == "class") return GraphLevel::Class;
    if (text == "symbol") return GraphLevel::Symbol;
    throw UsageError("niveau inconnu « " + text + " » (file, class, symbol)");
}

using Flags = std::map<std::string, std::function<void(Options&)>>;
using Values = std::map<std::string, std::function<void(Options&, const std::string&)>>;

const Flags& flags() {
    const auto keep = [](std::set<EdgeKind> kinds) {
        return [kinds = std::move(kinds)](Options& o) {
            o.graph.kinds.insert(kinds.begin(), kinds.end());
        };
    };
    static const Flags table{
        {"--deep", [](Options& o) { o.deep = true; }},
        {"--header-cost", [](Options& o) { o.headerCost = true; }},
        {"--quiet", [](Options& o) { o.quiet = true; }},
        {"-q", [](Options& o) { o.quiet = true; }},
        {"--no-open", [](Options& o) { o.noOpen = true; }},
        {"--no-allocations", [](Options& o) { o.noAllocations = true; }},
        {"--no-baseline", [](Options& o) { o.noBaseline = true; }},
        {"--no-cache", [](Options& o) { o.noCache = true; }},
        {"--include-only", keep({EdgeKind::Include})},
        {"--calls-only", keep({EdgeKind::Call})},
        {"--inheritance-only", keep({EdgeKind::Inherit, EdgeKind::Compose})},
        {"--globals-only", keep({EdgeKind::GlobalUse})},
        {"--help", [](Options& o) { o.command = "help"; }},
        {"-h", [](Options& o) { o.command = "help"; }},
        {"--version", [](Options& o) { o.command = "version"; }},
    };
    return table;
}

const Values& values() {
    using Text = const std::string&;
    static const Values table{
        {"--config", [](Options& o, Text v) { o.configFile = v; }},
        {"--format", [](Options& o, Text v) { o.format = v; }},
        {"--output", [](Options& o, Text v) { o.output = v; }},
        {"-o", [](Options& o, Text v) { o.output = v; }},
        {"--plugin", [](Options& o, Text v) { o.plugins.push_back(v); }},
        {"--exclude", [](Options& o, Text v) { o.exclude.push_back(v); }},
        {"-I", [](Options& o, Text v) { o.includes.push_back(v); }},
        {"-D", [](Options& o, Text v) { o.defines.push_back(v); }},
        {"--std", [](Options& o, Text v) { o.standard = v; }},
        {"--configuration", [](Options& o, Text v) { o.configuration = v; }},
        {"--platform", [](Options& o, Text v) { o.platform = v; }},
        {"--min-severity", [](Options& o, Text v) { o.minSeverity = severityValue(v); }},
        {"--fail-on", [](Options& o, Text v) { o.failOn = severityValue(v); }},
        {"--jobs", [](Options& o, Text v) { o.jobs = numberValue(v); }},
        {"-j", [](Options& o, Text v) { o.jobs = numberValue(v); }},
        {"--project", [](Options& o, Text v) { o.project = v; }},
        {"--duration", [](Options& o, Text v) { o.duration = numberValue(v); }},
        {"--level", [](Options& o, Text v) { o.graph.level = levelValue(v); }},
    };
    return table;
}

/// Option à valeur : --nom=valeur, --nom valeur, -Nvaleur ou -N valeur.
struct SplitOption {
    std::string name;
    std::optional<std::string> value;
};

SplitOption splitOption(const std::string& argument) {
    if (!argument.starts_with("--")) {
        if (argument.size() == 2) return {argument, std::nullopt};
        return {argument.substr(0, 2), argument.substr(2)};
    }
    const auto equals = argument.find('=');
    if (equals == std::string::npos) return {argument, std::nullopt};
    return {argument.substr(0, equals), argument.substr(equals + 1)};
}

/// La première position est la commande, sauf si une option (--help) l'a fixée.
void assignPositional(std::vector<std::string> positional, Options& options) {
    if (options.command.empty() && !positional.empty()) {
        options.command = positional.front();
        positional.erase(positional.begin());
    }
    const bool runsProgram = options.command == "profile" || options.command == "sanitize";
    if (runsProgram && positional.size() > 1) {
        options.programArguments.insert(options.programArguments.begin(), positional.begin() + 1,
                                        positional.end());
        positional.resize(1);
    }
    if (positional.size() > 1) throw UsageError("argument en trop « " + positional[1] + " »");
    if (!positional.empty()) options.path = positional.front();
}

/// `--diff[=référence]`, ou `--diff référence` : le mot suivant n'est pris que s'il ne désigne
/// ni une option ni un chemin existant.
void readDiff(const std::vector<std::string>& arguments, std::size_t& i, Options& options) {
    std::string reference = "HEAD";
    std::error_code error;
    if (const auto equals = arguments[i].find('='); equals != std::string::npos) {
        reference = arguments[i].substr(equals + 1);
    } else if (i + 1 < arguments.size() && !arguments[i + 1].starts_with('-') &&
               !std::filesystem::exists(fromUtf8(arguments[i + 1]), error)) {
        reference = arguments[++i];
    }
    if (reference.empty() || reference.starts_with('-')) {
        throw UsageError("référence Git refusée « " + reference + " »");
    }
    options.diff = reference;
}

}  // namespace

Options parseOptions(const std::vector<std::string>& arguments) {
    Options options;
    std::vector<std::string> positional;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        if (argument == "--") {  // La suite est destinée au programme mesuré.
            options.programArguments.assign(arguments.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                                            arguments.end());
            break;
        }
        if (argument.size() < 2 || argument[0] != '-') {
            positional.push_back(argument);
            continue;
        }
        if (const auto flag = flags().find(argument); flag != flags().end()) {
            flag->second(options);
            continue;
        }
        if (argument == "--diff" || argument.starts_with("--diff=")) {
            readDiff(arguments, i, options);
            continue;
        }
        const auto [name, value] = splitOption(argument);
        const auto entry = values().find(name);
        if (entry == values().end()) throw UsageError("option inconnue « " + argument + " »");
        if (!value && ++i >= arguments.size()) throw UsageError("valeur attendue après " + name);
        entry->second(options, value ? *value : arguments[i]);
    }
    assignPositional(std::move(positional), options);
    if (options.diff && options.command != "scan" && options.command != "help") {
        throw UsageError("--diff ne vaut que pour scan");
    }
    return options;
}

}  // namespace dragon_eyes
