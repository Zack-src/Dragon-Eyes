#include "profile/sanitizer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>

#include "profile/function_locator.hpp"
#include "profile/sanitizer_log.hpp"
#include "util/files.hpp"
#include "util/process.hpp"

namespace fs = std::filesystem;

namespace dragon_eyes {

namespace {

constexpr const char* kHowToBuild =
    "Compiler avec -g -fsanitize=address,undefined, ou -g -fsanitize=thread (GCC, Clang), ou "
    "/Zi /fsanitize=address (Visual Studio)";

/// Dossier où les sanitizers écrivent leurs rapports, effacé à la fin.
class ReportFolder {
public:
    ReportFolder() {
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() / ("dragon-eyes-" + std::to_string(stamp));
        fs::create_directories(path_);
    }
    ~ReportFolder() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    ReportFolder(const ReportFolder&) = delete;
    ReportFolder& operator=(const ReportFolder&) = delete;

    const fs::path& path() const { return path_; }

    /// Un fichier par processus, dans l'ordre de leur nom pour un résultat stable.
    std::vector<std::string> reports() const {
        std::vector<fs::path> files;
        for (const auto& entry : fs::directory_iterator(path_)) files.push_back(entry.path());
        std::ranges::sort(files);
        std::vector<std::string> texts;
        texts.reserve(files.size());
        for (const auto& file : files) texts.push_back(readFile(file).value_or(""));
        return texts;
    }

private:
    fs::path path_;
};

/// Variable d'environnement modifiée le temps de l'exécution.
class ScopedVariable {
public:
    ScopedVariable(std::string name, const std::string& value)
        : name_(std::move(name)), previous_(environmentVariable(name_)) {
        setEnvironmentVariable(name_, value);
    }
    ~ScopedVariable() { setEnvironmentVariable(name_, previous_); }
    ScopedVariable(const ScopedVariable&) = delete;
    ScopedVariable& operator=(const ScopedVariable&) = delete;

private:
    std::string name_;
    std::optional<std::string> previous_;
};

#ifndef _WIN32
/// Programme qui donne le nom et la ligne d'une adresse. Vide si le sanitizer le trouvera seul, ou
/// s'il n'y en a pas.
std::string symbolizerPath() {
    if (findProgram("llvm-symbolizer")) return {};
    // Debian et Ubuntu rangent chaque version dans son dossier, hors du PATH.
    std::error_code error;
    std::string found;
    for (const auto& entry : fs::directory_iterator("/usr/lib", error)) {
        const fs::path candidate = entry.path() / "bin" / "llvm-symbolizer";
        const bool isLlvm = entry.path().filename().string().starts_with("llvm-");
        if (isLlvm && fs::exists(candidate, error)) found = toUtf8(candidate);
    }
    if (!found.empty()) return found;
    const auto fallback = findProgram("addr2line");
    return fallback ? toUtf8(*fallback) : std::string{};
}
#endif

/// Nos réglages passent après ceux de l'utilisateur : il nous faut les rapports.
std::string sanitizerOptions(const char* variable, const fs::path& folder) {
    std::string options = environmentVariable(variable).value_or("");
    if (!options.empty()) options += ':';
    // Entre apostrophes : sous Windows, le chemin contient un ':'.
    options += "log_path='" + toUtf8(folder / "report") + "':halt_on_error=0:color=never";
    options += ":print_stacktrace=1";
#ifndef _WIN32
    if (options.find("external_symbolizer_path") == std::string::npos) {
        const std::string symbolizer = symbolizerPath();
        if (!symbolizer.empty()) options += ":external_symbolizer_path='" + symbolizer + "'";
    }
#endif
    return options;
}

/// Sanitizers présents dans un exécutable, d'après les fonctions de leur bibliothèque.
std::vector<std::string> sanitizersIn(const fs::path& program) {
    struct Mark {
        const char* name;
        std::vector<std::string> texts;
    };
    static const std::array marks{
        Mark{"AddressSanitizer", {"__asan_init", "clang_rt.asan"}},
        Mark{"ThreadSanitizer", {"__tsan_init"}},
        Mark{"MemorySanitizer", {"__msan_init"}},
        Mark{"LeakSanitizer", {"liblsan.so", "__lsan_init"}},
        Mark{"UndefinedBehaviorSanitizer", {"libubsan.so", "__ubsan_default_options"}},
    };
    const std::string content = readFile(program).value_or("");
    std::vector<std::string> found;
    for (const Mark& mark : marks) {
        const bool present = std::ranges::any_of(mark.texts, [&](const std::string& text) {
            return content.find(text) != std::string::npos;
        });
        if (present) found.emplace_back(mark.name);
    }
    return found;
}

/// Même erreur au même endroit : une boucle ou plusieurs processus la répètent.
std::string identityOf(const SanitizerFinding& finding) {
    std::string identity = finding.tool + '\n' + finding.kind;
    for (const SanitizerStack& stack : finding.stacks) {
        for (const StackFrame& frame : stack.frames) {
            identity += '\n' + frame.function + frame.file + std::to_string(frame.line);
        }
    }
    return identity;
}

class Collector {
public:
    Collector(const Project& project, SanitizerRun& run) : locator_(project), run_(run) {}

    void add(std::string_view report) {
        SanitizerLog log = parseSanitizerLog(report);
        for (auto& failure : log.failures) addFailure(failure);
        for (SanitizerFinding& finding : log.findings) add(std::move(finding));
    }

    /// Faux si aucune pile ne passe par une source du projet.
    bool matched() const { return matched_; }

private:
    void add(SanitizerFinding finding) {
        for (SanitizerStack& stack : finding.stacks) {
            auto last = stack.frames.begin();
            for (auto frame = last; frame != stack.frames.end(); ++frame) {
                if (locator_.locate(*frame)) last = frame + 1;
            }
            if (last == stack.frames.begin()) continue;
            matched_ = true;
            // Ce qui appelle main() ou la fonction d'un fil n'apprend rien.
            stack.frames.erase(last, stack.frames.end());
        }
        const auto [known, isNew] = index_.try_emplace(identityOf(finding), run_.findings.size());
        if (isNew) {
            run_.findings.push_back(std::move(finding));
        } else {
            ++run_.findings[known->second].count;
        }
    }

    void addFailure(std::string failure) {
        if (failure.find("unexpected memory mapping") != std::string::npos) {
            failure +=
                ". Relancer sans adresses aléatoires : setarch -R dragon-eyes sanitize ..., ou "
                "sudo sysctl vm.mmap_rnd_bits=28";
        }
        if (std::ranges::find(run_.notes, failure) == run_.notes.end()) {
            run_.notes.push_back(std::move(failure));
        }
    }

    FunctionLocator locator_;
    SanitizerRun& run_;
    std::map<std::string, std::size_t> index_;
    bool matched_ = false;
};

/// Absence d'erreur et absence de contrôle se ressemblent : ce qui les distingue doit être dit.
void explain(SanitizerRun& run, bool matched, bool anyReport) {
    constexpr int kMissingLibrary = static_cast<int>(0xC0000135);
    if (run.exitCode == kMissingLibrary) {
        run.notes.emplace_back(
            "Une DLL manque, sans doute clang_rt.asan_dynamic-x86_64.dll : lancer la commande "
            "depuis « x64 Native Tools Command Prompt », ou copier la DLL à côté du programme");
    } else if (run.tools.empty() && !anyReport) {
        run.notes.push_back(std::string("Aucun sanitizer reconnu dans ce programme : l'absence "
                                        "d'erreur ne prouve rien, sauf s'il en lance d'autres. ") +
                            kHowToBuild);
    }
    if (!run.findings.empty() && !matched) {
        run.notes.emplace_back(
            "Aucune source du projet analysé reconnue dans les piles : compiler avec -g ou /Zi, "
            "installer llvm-symbolizer ou addr2line, ou indiquer les sources avec --project");
    }
    if (run.stopped) {
        run.notes.emplace_back(
            "Programme arrêté par --duration : les fuites n'ont pas été "
            "recherchées");
    }
}

}  // namespace

SanitizerRun runSanitized(const std::vector<std::string>& command, unsigned durationSeconds,
                          const Project& project) {
    SanitizerRun run;
    run.program = command.front();
    run.arguments.assign(command.begin() + 1, command.end());
    run.tools = sanitizersIn(fromUtf8(run.program));

    std::string errors;
    const ReportFolder folder;
    {
        std::vector<std::unique_ptr<ScopedVariable>> variables;
        for (const char* name :
             {"ASAN_OPTIONS", "LSAN_OPTIONS", "MSAN_OPTIONS", "TSAN_OPTIONS", "UBSAN_OPTIONS"}) {
            variables.push_back(
                std::make_unique<ScopedVariable>(name, sanitizerOptions(name, folder.path())));
        }
        const auto launched = runAttached(command, durationSeconds);
        if (!launched) throw std::runtime_error("lancement impossible : " + run.program);
        run.exitCode = launched->exitCode;
        run.stopped = launched->stopped;
        errors = launched->errors;
    }

    Collector collector(project, run);
    auto reports = folder.reports();
    // Avec GCC, UndefinedBehaviorSanitizer joint à un autre ignore log_path.
    if (errors.find("runtime error: ") != std::string::npos) reports.push_back(errors);
    for (const auto& report : reports) collector.add(report);
    explain(run, collector.matched(), !reports.empty());
    return run;
}

}  // namespace dragon_eyes
